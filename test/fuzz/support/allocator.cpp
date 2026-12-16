#include "fuzz/allocator.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <new>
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

[[nodiscard]] auto Allocate(std::size_t bytes) -> void* {
  if (IsStepping() && State().Fails()) {
    throw std::bad_alloc{};
  }

  if (void* allocation = std::malloc(bytes == 0 ? 1 : bytes)) {
    return allocation;
  }

  throw std::bad_alloc{};
}

[[nodiscard]] auto AllocateAligned(std::size_t bytes, std::align_val_t align)
    -> void* {
  if (IsStepping() && State().Fails()) {
    throw std::bad_alloc{};
  }

  const auto alignment = static_cast<std::size_t>(align);
  const std::size_t rounded =
      (std::max(bytes, 1UZ) + alignment - 1) & ~(alignment - 1);
#ifdef _WIN32
  void* const allocation = _aligned_malloc(rounded, alignment);
#else
  void* const allocation = std::aligned_alloc(alignment, rounded);
#endif
  if (allocation == nullptr) {
    throw std::bad_alloc{};
  }

  return allocation;
}

void FreeAligned(void* allocation) noexcept {
#ifdef _WIN32
  _aligned_free(allocation);
#else
  std::free(allocation);
#endif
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

// Replace every global allocation function, not just the throwing ones, so
// that sanitizers never see memory from one family freed by the other.

// NOLINTBEGIN(readability-inconsistent-declaration-parameter-name)
auto operator new(std::size_t bytes) -> void* {
  return smolqlite::fuzz::Allocate(bytes);
}

auto operator new[](std::size_t bytes) -> void* {
  return smolqlite::fuzz::Allocate(bytes);
}

auto operator new(std::size_t bytes, const std::nothrow_t& /*tag*/) noexcept
    -> void* {
  try {
    return smolqlite::fuzz::Allocate(bytes);
  } catch (const std::bad_alloc&) {
    return nullptr;
  }
}

auto operator new[](std::size_t bytes, const std::nothrow_t& /*tag*/) noexcept
    -> void* {
  try {
    return smolqlite::fuzz::Allocate(bytes);
  } catch (const std::bad_alloc&) {
    return nullptr;
  }
}

auto operator new(std::size_t bytes, std::align_val_t align) -> void* {
  return smolqlite::fuzz::AllocateAligned(bytes, align);
}

auto operator new[](std::size_t bytes, std::align_val_t align) -> void* {
  return smolqlite::fuzz::AllocateAligned(bytes, align);
}

auto operator new(std::size_t bytes, std::align_val_t align,
                  const std::nothrow_t& /*tag*/) noexcept -> void* {
  try {
    return smolqlite::fuzz::AllocateAligned(bytes, align);
  } catch (const std::bad_alloc&) {
    return nullptr;
  }
}

auto operator new[](std::size_t bytes, std::align_val_t align,
                    const std::nothrow_t& /*tag*/) noexcept -> void* {
  try {
    return smolqlite::fuzz::AllocateAligned(bytes, align);
  } catch (const std::bad_alloc&) {
    return nullptr;
  }
}

void operator delete(void* allocation) noexcept {
  std::free(allocation);
}

void operator delete[](void* allocation) noexcept {
  std::free(allocation);
}

void operator delete(void* allocation, std::size_t /*bytes*/) noexcept {
  std::free(allocation);
}

void operator delete[](void* allocation, std::size_t /*bytes*/) noexcept {
  std::free(allocation);
}

void operator delete(void* allocation, const std::nothrow_t& /*tag*/) noexcept {
  std::free(allocation);
}

void operator delete[](void* allocation,
                       const std::nothrow_t& /*tag*/) noexcept {
  std::free(allocation);
}

void operator delete(void* allocation, std::align_val_t /*align*/) noexcept {
  smolqlite::fuzz::FreeAligned(allocation);
}

void operator delete[](void* allocation, std::align_val_t /*align*/) noexcept {
  smolqlite::fuzz::FreeAligned(allocation);
}

void operator delete(void* allocation, std::size_t /*bytes*/,
                     std::align_val_t /*align*/) noexcept {
  smolqlite::fuzz::FreeAligned(allocation);
}

void operator delete[](void* allocation, std::size_t /*bytes*/,
                       std::align_val_t /*align*/) noexcept {
  smolqlite::fuzz::FreeAligned(allocation);
}

void operator delete(void* allocation, std::align_val_t /*align*/,
                     const std::nothrow_t& /*tag*/) noexcept {
  smolqlite::fuzz::FreeAligned(allocation);
}

void operator delete[](void* allocation, std::align_val_t /*align*/,
                       const std::nothrow_t& /*tag*/) noexcept {
  smolqlite::fuzz::FreeAligned(allocation);
}
// NOLINTEND(readability-inconsistent-declaration-parameter-name)
