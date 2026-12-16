#include "fuzz/memfs.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fuzz/connection.hpp"

namespace smolqlite::fuzz {

namespace {

[[nodiscard]] auto HasFlag(int flags, int flag) noexcept -> bool {
  return (static_cast<unsigned>(flags) & static_cast<unsigned>(flag)) != 0;
}

constexpr std::size_t kSectorBytes = 512;
constexpr int kPathBytes = 512;
constexpr sqlite3_int64 kNowJulianMs = 212'633'985'600'000;

using Bytes = std::vector<std::byte>;

/// One file's contents, locks and WAL index, shared by every handle on it.
struct File {
  Bytes Current;
  Bytes Durable;
  std::vector<bool> Dirty;
  bool Temporary = false;

  int Readers = 0;
  const void* Reserved = nullptr;
  const void* Pending = nullptr;
  const void* Exclusive = nullptr;

  std::vector<std::vector<std::byte>> Shm;
  int ShmMappings = 0;
  std::array<int, SQLITE_SHM_NLOCK> ShmReaders{};
  std::array<const void*, SQLITE_SHM_NLOCK> ShmWriter{};

  void Write(std::span<const std::byte> bytes, std::size_t offset) {
    if (Current.size() < offset + bytes.size()) {
      Current.resize(offset + bytes.size());
    }

    std::ranges::copy(bytes,
                      Current.begin() + static_cast<std::ptrdiff_t>(offset));
    if (Dirty.size() < offset + bytes.size()) {
      Dirty.reserve(Current.capacity());
      Dirty.resize(offset + bytes.size());
    }

    std::ranges::fill_n(Dirty.begin() + static_cast<std::ptrdiff_t>(offset),
                        static_cast<std::ptrdiff_t>(bytes.size()), true);
  }

  void Sync() {
    Durable = Current;
    Dirty.clear();
  }

  [[nodiscard]] auto Torn(std::mt19937_64& rng) const -> Bytes {
    enum class Fate : std::uint8_t { kLost, kWritten, kGarbled };
    constexpr std::array kFates = {Fate::kLost, Fate::kWritten, Fate::kGarbled};

    const auto sector = [](const Bytes& from, std::size_t begin,
                           std::size_t end) -> std::span<const std::byte> {
      const std::size_t clamped = std::min(end, from.size());
      return std::span{from}.subspan(std::min(begin, clamped),
                                     clamped - std::min(begin, clamped));
    };

    const auto dirty = [this](std::size_t offset) -> bool {
      return offset < Dirty.size() && Dirty[offset];
    };

    Bytes torn(rng() % 2 == 0 ? Current.size() : Durable.size());
    for (std::size_t begin = 0; begin < torn.size(); begin += kSectorBytes) {
      const std::size_t end = std::min(torn.size(), begin + kSectorBytes);
      const bool written =
          std::ranges::any_of(std::views::iota(begin, end), dirty);
      const Fate fate =
          written ? kFates.at(rng() % kFates.size()) : Fate::kLost;
      const auto out = std::span{torn}.subspan(begin, end - begin);
      switch (fate) {
        case Fate::kLost:
          std::ranges::copy(sector(Durable, begin, end), out.begin());
          break;
        case Fate::kWritten:
          std::ranges::copy(sector(Current, begin, end), out.begin());
          break;
        case Fate::kGarbled:
          std::ranges::copy(sector(Durable, begin, end), out.begin());
          for (const std::size_t offset : std::views::iota(begin, end)) {
            if (dirty(offset)) {
              torn[offset] = static_cast<std::byte>(rng());
            }
          }
          break;
      }
    }

    return torn;
  }
};

class Filesystem {
 public:
  explicit Filesystem(std::uint64_t seed) : rng_(seed) {}

  [[nodiscard]] auto Vfs() noexcept -> sqlite3_vfs* { return &vfs_; }

  void CrashAt(std::uint64_t event) { crash_countdown_ = event; }

  void CancelCrash() noexcept { crash_countdown_.reset(); }

  [[nodiscard]] auto HasCrashed() const noexcept -> bool {
    return crashed_.has_value();
  }

  void Recover() {
    if (open_handles_ != 0) {
      Violation("memfs recovers after every connection closes",
                std::format("{} handles are open", open_handles_));
    }

    if (crashed_) {
      files_.clear();
      for (auto& [name, bytes] : *crashed_) {
        auto file = std::make_shared<File>();
        file->Current = bytes;
        file->Durable = std::move(bytes);
        files_.emplace(name, std::move(file));
      }
    }

    crashed_.reset();
    crash_countdown_.reset();
  }

  void FailAt(std::uint64_t operation, bool persistent) {
    fail_countdown_ = operation;
    fail_persistent_ = persistent;
    failed_ = false;
  }

  void StopFailing() noexcept {
    fail_countdown_.reset();
    fail_persistent_ = false;
    failed_ = false;
  }

  [[nodiscard]] auto HasFailed() const noexcept -> bool { return failed_; }

  [[nodiscard]] auto Crashes() -> bool {
    if (crashed_) {
      return true;
    }

    if (!crash_countdown_) {
      return false;
    }

    if (*crash_countdown_ > 0) {
      --*crash_countdown_;
      return false;
    }

    crashed_.emplace();
    for (const auto& [name, file] : files_) {
      if (!file->Temporary) {
        crashed_->emplace(name, file->Torn(rng_));
      }
    }

    return true;
  }

  [[nodiscard]] auto Fails() noexcept -> bool {
    if (crashed_) {
      return true;
    }

    if (!fail_countdown_) {
      return false;
    }

    if (*fail_countdown_ > 0) {
      --*fail_countdown_;
      return false;
    }

    failed_ = true;
    if (!fail_persistent_) {
      fail_countdown_.reset();
    }

    return true;
  }

  [[nodiscard]] auto Open(const char* path, int flags)
      -> std::optional<std::pair<std::string, std::shared_ptr<File>>> {
    std::string name = path != nullptr
                           ? std::string{path}
                           : std::format("memfs-temporary-{}", temporaries_++);
    if (const auto found = files_.find(name); found != files_.end()) {
      ++open_handles_;
      return std::pair{std::move(name), found->second};
    }

    if (!HasFlag(flags, SQLITE_OPEN_CREATE)) {
      return std::nullopt;
    }

    auto file = std::make_shared<File>();
    file->Temporary =
        path == nullptr || HasFlag(flags, SQLITE_OPEN_DELETEONCLOSE);
    files_.emplace(name, file);
    ++open_handles_;
    return std::pair{std::move(name), std::move(file)};
  }

  void Close(const std::string& name, const std::shared_ptr<File>& file,
             bool remove) {
    --open_handles_;
    if (const auto found = files_.find(name);
        remove && found != files_.end() && found->second == file) {
      files_.erase(found);
    }
  }

  [[nodiscard]] auto Delete(std::string_view name) -> int {
    if (const auto found = files_.find(name); found != files_.end()) {
      if (!found->second->Temporary && Crashes()) {
        return SQLITE_IOERR_DELETE;
      }

      files_.erase(found);
      return SQLITE_OK;
    }

    return SQLITE_IOERR_DELETE_NOENT;
  }

  [[nodiscard]] auto Exists(std::string_view name) const -> bool {
    const auto found = files_.find(name);
    return found != files_.end() && !found->second->Current.empty();
  }

  void Fill(std::span<std::byte> out) {
    std::ranges::generate(
        out, [this] -> std::byte { return static_cast<std::byte>(rng_()); });
  }

 private:
  sqlite3_vfs vfs_{};
  std::mt19937_64 rng_;
  std::map<std::string, std::shared_ptr<File>, std::less<>> files_;
  std::uint64_t temporaries_ = 0;
  std::size_t open_handles_ = 0;
  std::optional<std::uint64_t> crash_countdown_;
  std::optional<std::map<std::string, Bytes>> crashed_;
  std::optional<std::uint64_t> fail_countdown_;
  bool fail_persistent_ = false;
  bool failed_ = false;

  friend struct Vfs;
};

struct Open {
  Filesystem& Fs;
  std::string Name;
  std::shared_ptr<File> Data;
  bool DeleteOnClose;
  int Lock = SQLITE_LOCK_NONE;
  bool ShmMapped = false;
  std::uint16_t ShmShared = 0;
  std::uint16_t ShmExclusive = 0;

  [[nodiscard]] auto Counts() const noexcept -> bool {
    return !Data->Temporary;
  }

  [[nodiscard]] auto Read(std::span<std::byte> out, std::size_t offset) -> int {
    if (Fs.Fails()) {
      return SQLITE_IOERR_READ;
    }

    const Bytes& bytes = Data->Current;
    const std::size_t available =
        offset < bytes.size() ? std::min(out.size(), bytes.size() - offset) : 0;
    std::ranges::copy(
        std::span{bytes}.subspan(std::min(offset, bytes.size()), available),
        out.begin());
    if (available == out.size()) {
      return SQLITE_OK;
    }

    std::ranges::fill(out.subspan(available), std::byte{0});
    return SQLITE_IOERR_SHORT_READ;
  }

  [[nodiscard]] auto Write(std::span<const std::byte> bytes, std::size_t offset)
      -> int {
    if (Counts() && Fs.Crashes()) {
      return SQLITE_IOERR_WRITE;
    }

    if (Fs.Fails()) {
      return offset + bytes.size() > Data->Current.size() ? SQLITE_FULL
                                                          : SQLITE_IOERR_WRITE;
    }

    if (!bytes.empty()) {
      Data->Write(bytes, offset);
    }

    return SQLITE_OK;
  }

  [[nodiscard]] auto Truncate(std::size_t size) -> int {
    if ((Counts() && Fs.Crashes()) || Fs.Fails()) {
      return SQLITE_IOERR_TRUNCATE;
    }

    Data->Current.resize(size);
    return SQLITE_OK;
  }

  [[nodiscard]] auto Sync() -> int {
    if ((Counts() && Fs.Crashes()) || Fs.Fails()) {
      return SQLITE_IOERR_FSYNC;
    }

    Data->Sync();
    return SQLITE_OK;
  }

  [[nodiscard]] auto TakeLock(int level) noexcept -> int {
    File& file = *Data;
    if (Lock >= level) {
      return SQLITE_OK;
    }

    if (level == SQLITE_LOCK_SHARED) {
      if (file.Pending != nullptr || file.Exclusive != nullptr) {
        return SQLITE_BUSY;
      }

      ++file.Readers;
      Lock = SQLITE_LOCK_SHARED;
      return SQLITE_OK;
    }

    if (level == SQLITE_LOCK_RESERVED) {
      if (file.Reserved != nullptr) {
        return SQLITE_BUSY;
      }

      file.Reserved = this;
      Lock = SQLITE_LOCK_RESERVED;
      return SQLITE_OK;
    }

    if (file.Pending != nullptr && file.Pending != this) {
      return SQLITE_BUSY;
    }

    file.Pending = this;
    Lock = SQLITE_LOCK_PENDING;
    if (file.Readers > 1) {
      return SQLITE_BUSY;
    }

    file.Exclusive = this;
    Lock = SQLITE_LOCK_EXCLUSIVE;
    return SQLITE_OK;
  }

  void DropLock(int level) noexcept {
    File& file = *Data;
    if (Lock <= level) {
      return;
    }

    for (const void** owner :
         {&file.Reserved, &file.Pending, &file.Exclusive}) {
      if (*owner == this) {
        *owner = nullptr;
      }
    }

    if (level == SQLITE_LOCK_NONE) {
      --file.Readers;
    }

    Lock = level;
  }

  [[nodiscard]] auto IsReserved() const noexcept -> bool {
    return Data->Reserved != nullptr || Data->Pending != nullptr ||
           Data->Exclusive != nullptr;
  }

  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  [[nodiscard]] auto MapShm(std::size_t region, std::size_t bytes, bool extend)
      -> std::byte* {
    if (!ShmMapped) {
      ShmMapped = true;
      ++Data->ShmMappings;
    }

    auto& regions = Data->Shm;
    if (region >= regions.size() && extend) {
      while (regions.size() <= region) {
        regions.emplace_back(bytes);
      }
    }

    return region < regions.size() ? regions[region].data() : nullptr;
  }

  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  [[nodiscard]] auto LockShm(int first, int count, int flags) noexcept -> int {
    File& file = *Data;
    const auto slots = std::views::iota(first, first + count);
    const auto bit = [](int slot) -> std::uint16_t {
      return static_cast<std::uint16_t>(1U << static_cast<unsigned>(slot));
    };

    if (HasFlag(flags, SQLITE_SHM_UNLOCK)) {
      for (const int slot : slots) {
        if ((ShmShared & bit(slot)) != 0) {
          --file.ShmReaders[static_cast<std::size_t>(slot)];
        }

        if ((ShmExclusive & bit(slot)) != 0) {
          file.ShmWriter[static_cast<std::size_t>(slot)] = nullptr;
        }

        ShmShared &= static_cast<std::uint16_t>(~bit(slot));
        ShmExclusive &= static_cast<std::uint16_t>(~bit(slot));
      }

      return SQLITE_OK;
    }

    const auto taken_by_other = [&](int slot) -> bool {
      const void* writer = file.ShmWriter[static_cast<std::size_t>(slot)];
      const int readers = file.ShmReaders[static_cast<std::size_t>(slot)] -
                          ((ShmShared & bit(slot)) != 0 ? 1 : 0);
      return (writer != nullptr && writer != this) ||
             (HasFlag(flags, SQLITE_SHM_EXCLUSIVE) && readers > 0);
    };

    if (std::ranges::any_of(slots, taken_by_other)) {
      return SQLITE_BUSY;
    }

    for (const int slot : slots) {
      if (HasFlag(flags, SQLITE_SHM_EXCLUSIVE)) {
        file.ShmWriter[static_cast<std::size_t>(slot)] = this;
        ShmExclusive |= bit(slot);
      } else if ((ShmShared & bit(slot)) == 0) {
        ++file.ShmReaders[static_cast<std::size_t>(slot)];
        ShmShared |= bit(slot);
      }
    }

    return SQLITE_OK;
  }

  void UnmapShm() noexcept {
    if (!ShmMapped) {
      return;
    }

    static_cast<void>(LockShm(0, SQLITE_SHM_NLOCK, SQLITE_SHM_UNLOCK));
    ShmMapped = false;
    if (--Data->ShmMappings == 0) {
      Data->Shm.clear();
    }
  }
};

/// A `sqlite3_file` as this VFS fills it in; `Open` holds the C++ state.
struct Handle {
  sqlite3_file Base;
  Open* State;
};

[[nodiscard]] auto Of(sqlite3_file* file) noexcept -> Open& {
  return *reinterpret_cast<Handle*>(file)->State;
}

[[nodiscard]] auto Of(const sqlite3_vfs* vfs) noexcept -> Filesystem& {
  return *static_cast<Filesystem*>(vfs->pAppData);
}

template <typename F>
[[nodiscard]] auto Guarded(int error, F&& body) noexcept -> int {
  try {
    return std::forward<F>(body)();
  } catch (const std::bad_alloc&) {
    return error;
  } catch (...) {
    std::abort();
  }
}

struct Vfs {
  // NOLINTBEGIN(bugprone-easily-swappable-parameters)
  static constexpr sqlite3_io_methods kMethods = {
      .iVersion = 2,
      .xClose = [](sqlite3_file* file) noexcept -> int {
        auto* const handle = reinterpret_cast<Handle*>(file);
        Open* const open = handle->State;
        open->UnmapShm();
        open->DropLock(SQLITE_LOCK_NONE);
        open->Fs.Close(open->Name, open->Data, open->DeleteOnClose);
        delete open;
        handle->State = nullptr;
        return SQLITE_OK;
      },
      .xRead = [](sqlite3_file* file, void* out, int amount,
                  sqlite3_int64 offset) noexcept -> int {
        return Of(file).Read(std::span{static_cast<std::byte*>(out),
                                       static_cast<std::size_t>(amount)},
                             static_cast<std::size_t>(offset));
      },
      .xWrite = [](sqlite3_file* file, const void* bytes, int amount,
                   sqlite3_int64 offset) noexcept -> int {
        return Guarded(SQLITE_IOERR_NOMEM, [&] -> int {
          return Of(file).Write(std::span{static_cast<const std::byte*>(bytes),
                                          static_cast<std::size_t>(amount)},
                                static_cast<std::size_t>(offset));
        });
      },
      .xTruncate = [](sqlite3_file* file, sqlite3_int64 size) noexcept -> int {
        return Guarded(SQLITE_IOERR_NOMEM, [&] -> int {
          return Of(file).Truncate(static_cast<std::size_t>(size));
        });
      },
      .xSync = [](sqlite3_file* file, int) noexcept -> int {
        return Guarded(SQLITE_IOERR_NOMEM,
                       [&] -> int { return Of(file).Sync(); });
      },
      .xFileSize = [](sqlite3_file* file, sqlite3_int64* size) noexcept -> int {
        *size = static_cast<sqlite3_int64>(Of(file).Data->Current.size());
        return SQLITE_OK;
      },
      .xLock = [](sqlite3_file* file, int level) noexcept -> int {
        return Of(file).TakeLock(level);
      },
      .xUnlock = [](sqlite3_file* file, int level) noexcept -> int {
        Of(file).DropLock(level);
        return SQLITE_OK;
      },
      .xCheckReservedLock = [](sqlite3_file* file, int* out) noexcept -> int {
        *out = Of(file).IsReserved() ? 1 : 0;
        return SQLITE_OK;
      },
      .xFileControl = [](sqlite3_file*, int, void*) noexcept -> int {
        return SQLITE_NOTFOUND;
      },
      .xSectorSize = [](sqlite3_file*) noexcept -> int {
        return static_cast<int>(kSectorBytes);
      },
      .xDeviceCharacteristics = [](sqlite3_file*) noexcept -> int {
        return SQLITE_IOCAP_POWERSAFE_OVERWRITE;
      },
      .xShmMap = [](sqlite3_file* file, int region, int bytes, int extend,
                    void volatile** out) noexcept -> int {
        Open& open = Of(file);
        if (open.Fs.HasCrashed()) {
          *out = nullptr;
          return SQLITE_IOERR_SHMMAP;
        }

        return Guarded(SQLITE_IOERR_NOMEM, [&] -> int {
          *out = open.MapShm(static_cast<std::size_t>(region),
                             static_cast<std::size_t>(bytes), extend != 0);
          return SQLITE_OK;
        });
      },
      .xShmLock = [](sqlite3_file* file, int first, int count,
                     int flags) noexcept -> int {
        return Of(file).LockShm(first, count, flags);
      },
      .xShmBarrier = [](sqlite3_file*) noexcept -> void {},
      .xShmUnmap = [](sqlite3_file* file, int) noexcept -> int {
        Of(file).UnmapShm();
        return SQLITE_OK;
      },
      .xFetch = nullptr,
      .xUnfetch = nullptr,
  };
  // NOLINTEND(bugprone-easily-swappable-parameters)

  static void Install(Filesystem& filesystem) {
    sqlite3_vfs& vfs = filesystem.vfs_;
    vfs.iVersion = 2;
    vfs.szOsFile = sizeof(Handle);
    vfs.mxPathname = kPathBytes;
    vfs.zName = Memfs::kName;
    vfs.pAppData = &filesystem;
    vfs.xOpen = [](sqlite3_vfs* self, sqlite3_filename path, sqlite3_file* file,
                   int flags, int* out_flags) noexcept -> int {
      file->pMethods = nullptr;
      return Guarded(SQLITE_NOMEM, [&] -> int {
        auto opened = Of(self).Open(path, flags);
        if (!opened) {
          return SQLITE_CANTOPEN;
        }

        auto& [name, data] = *opened;
        const bool remove = HasFlag(flags, SQLITE_OPEN_DELETEONCLOSE);
        reinterpret_cast<Handle*>(file)->State =
            std::make_unique<Open>(Open{
                                       .Fs = Of(self),
                                       .Name = std::move(name),
                                       .Data = std::move(data),
                                       .DeleteOnClose = remove,
                                   })
                .release();
        file->pMethods = &kMethods;
        if (out_flags != nullptr) {
          *out_flags = flags;
        }

        return SQLITE_OK;
      });
    };
    vfs.xDelete = [](sqlite3_vfs* self, const char* path, int) noexcept -> int {
      return Guarded(SQLITE_IOERR_NOMEM,
                     [&] -> int { return Of(self).Delete(path); });
    };
    vfs.xAccess = [](sqlite3_vfs* self, const char* path, int,
                     int* out) noexcept -> int {
      *out = Of(self).Exists(path) ? 1 : 0;
      return SQLITE_OK;
    };
    vfs.xFullPathname = [](sqlite3_vfs*, const char* path, int size,
                           char* out) noexcept -> int {
      const std::string_view name{path};
      if (std::cmp_greater_equal(name.size(), size)) {
        return SQLITE_CANTOPEN;
      }

      *std::ranges::copy(name, out).out = '\0';
      return SQLITE_OK;
    };
    vfs.xRandomness = [](sqlite3_vfs* self, int size,
                         char* out) noexcept -> int {
      Of(self).Fill(std::span{reinterpret_cast<std::byte*>(out),
                              static_cast<std::size_t>(size)});
      return size;
    };
    vfs.xSleep = [](sqlite3_vfs*, int microseconds) noexcept -> int {
      return microseconds;
    };
    vfs.xCurrentTime = [](sqlite3_vfs*, double* now) noexcept -> int {
      constexpr double kMsPerDay = 86'400'000.0;
      *now = static_cast<double>(kNowJulianMs) / kMsPerDay;
      return SQLITE_OK;
    };
    vfs.xGetLastError = [](sqlite3_vfs*, int, char*) noexcept -> int {
      return 0;
    };
    vfs.xCurrentTimeInt64 = [](sqlite3_vfs*,
                               sqlite3_int64* now) noexcept -> int {
      *now = kNowJulianMs;
      return SQLITE_OK;
    };
  }
};

}  // namespace

struct Memfs::State : Filesystem {
  using Filesystem::Filesystem;
};

Memfs::Memfs(std::uint64_t seed) : state_(std::make_unique<State>(seed)) {
  Vfs::Install(*state_);
  if (const int code = sqlite3_vfs_register(state_->Vfs(), 0);
      code != SQLITE_OK) {
    Violation("memfs registers", sqlite3_errstr(code));
  }
}

Memfs::~Memfs() {
  sqlite3_vfs_unregister(state_->Vfs());
}

void Memfs::CrashAt(std::uint64_t event) {
  state_->CrashAt(event);
}

void Memfs::CancelCrash() noexcept {
  state_->CancelCrash();
}

auto Memfs::HasCrashed() const noexcept -> bool {
  return state_->HasCrashed();
}

void Memfs::Recover() {
  state_->Recover();
}

void Memfs::FailAt(std::uint64_t operation, bool persistent) {
  state_->FailAt(operation, persistent);
}

void Memfs::StopFailing() noexcept {
  state_->StopFailing();
}

auto Memfs::HasFailed() const noexcept -> bool {
  return state_->HasFailed();
}

}  // namespace smolqlite::fuzz
