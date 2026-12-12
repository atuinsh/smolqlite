#include "fuzz/allocator.hpp"

#include <sqlite3.h>

#include <cstdint>
#include <optional>
#include <string_view>

#include "fuzz/connection.hpp"

namespace smolqlite::fuzz {

namespace {

struct Faults {
  sqlite3_mem_methods Inner{};
  std::optional<std::uint64_t> Countdown;
  bool Persistent = false;
  bool Failed = false;

  [[nodiscard]] auto Fails() noexcept -> bool {
    if (!Countdown) {
      return false;
    }

    if (*Countdown > 0) {
      --*Countdown;
      return false;
    }

    Failed = true;
    if (!Persistent) {
      Countdown.reset();
    }

    return true;
  }
};

[[nodiscard]] auto State() noexcept -> Faults& {
  static Faults faults;
  return faults;
}

}  // namespace

void InstallFailingAllocator() {
  Faults& faults = State();
  if (sqlite3_config(SQLITE_CONFIG_GETMALLOC, &faults.Inner) != SQLITE_OK) {
    Violation("sqlite reports its allocator", "");
  }

  sqlite3_mem_methods methods = faults.Inner;
  methods.xMalloc = [](int bytes) noexcept -> void* {
    return State().Fails() ? nullptr : State().Inner.xMalloc(bytes);
  };
  methods.xRealloc = [](void* allocation, int bytes) noexcept -> void* {
    return State().Fails() ? nullptr
                           : State().Inner.xRealloc(allocation, bytes);
  };
  if (sqlite3_config(SQLITE_CONFIG_MALLOC, &methods) != SQLITE_OK) {
    Violation("sqlite takes the failing allocator before it initializes", "");
  }
}

void FailAllocationAt(std::uint64_t allocation, bool persistent) {
  Faults& faults = State();
  faults.Countdown = allocation;
  faults.Persistent = persistent;
  faults.Failed = false;
}

void StopFailingAllocations() noexcept {
  State().Countdown.reset();
  State().Persistent = false;
  State().Failed = false;
}

auto HasAllocationFailed() noexcept -> bool {
  return State().Failed;
}

}  // namespace smolqlite::fuzz
