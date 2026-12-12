#ifndef SMOLQLITE_FUZZ_ALLOCATOR_HPP
#define SMOLQLITE_FUZZ_ALLOCATOR_HPP

#include <cstdint>

namespace smolqlite::fuzz {

/// Route sqlite's allocations through a hook that can fail them.
///
/// Call before anything initializes sqlite, since sqlite fixes its allocator
/// then.
void InstallFailingAllocator();

/// Fail the `allocation`th sqlite allocation, or C++ allocation made while
/// `IsStepping`, from now, and every one after it if `persistent`.
void FailAllocationAt(std::uint64_t allocation, bool persistent);
/// Stop failing allocations and forget that any failed.
void StopFailingAllocations() noexcept;
[[nodiscard]] auto HasAllocationFailed() noexcept -> bool;

}  // namespace smolqlite::fuzz

#endif  // SMOLQLITE_FUZZ_ALLOCATOR_HPP
