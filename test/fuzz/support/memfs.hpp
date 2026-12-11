#ifndef SMOLQLITE_FUZZ_MEMFS_HPP
#define SMOLQLITE_FUZZ_MEMFS_HPP

#include <cstdint>
#include <memory>

namespace smolqlite::fuzz {

/// An in-memory sqlite VFS that can lose power and fail I/O on demand.
///
/// Every file keeps the bytes the last sync made durable apart from the bytes
/// readers see. A crash keeps, drops or garbles the bytes each 512-byte sector
/// took since that sync and leaves the rest of the sector alone: the
/// powersafe overwrite the unix VFS reports. Without it, plain sqlite 3.54.1
/// loses a WAL commit when a crash tears its sector padding and a second
/// crash garbles the sector the next transaction starts in. Locks and the WAL
/// index are shared between connections, so several connections can open one
/// file.
class Memfs final {
 public:
  /// Register the VFS as `memfs`; `seed` picks how crashes tear sectors.
  explicit Memfs(std::uint64_t seed);

  Memfs(const Memfs&) = delete;
  Memfs(Memfs&&) = delete;
  auto operator=(const Memfs&) -> Memfs& = delete;
  auto operator=(Memfs&&) -> Memfs& = delete;

  /// Unregister the VFS; every connection must be closed by then.
  ~Memfs();

  static constexpr const char* kName = "memfs";

  /// Lose power just before the `event`th write, sync, truncate or delete
  /// from now, then fail all I/O until `Recover`.
  void CrashAt(std::uint64_t event);
  /// Stop a crash `CrashAt` scheduled that has not happened yet.
  void CancelCrash() noexcept;
  [[nodiscard]] auto HasCrashed() const noexcept -> bool;

  /// Replace every file with what survived the crash, and forget the WAL index
  /// as a reboot would; every connection must be closed by then.
  void Recover();

  /// Fail the `operation`th read, write, sync or truncate from now, and every
  /// one after it if `persistent`.
  void FailAt(std::uint64_t operation, bool persistent);
  /// Stop failing I/O and forget that any failed.
  void StopFailing() noexcept;
  [[nodiscard]] auto HasFailed() const noexcept -> bool;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace smolqlite::fuzz

#endif  // SMOLQLITE_FUZZ_MEMFS_HPP
