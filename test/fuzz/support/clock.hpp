#ifndef SMOLQLITE_FUZZ_CLOCK_HPP
#define SMOLQLITE_FUZZ_CLOCK_HPP

#include <chrono>

namespace smolqlite::fuzz {

/// Stops `std::chrono::system_clock` while it exists, so only `Advance` moves
/// the time that smolqlite sees.
class StoppedClock final {
 public:
  StoppedClock();
  StoppedClock(const StoppedClock&) = delete;
  StoppedClock(StoppedClock&&) = delete;
  auto operator=(const StoppedClock&) -> StoppedClock& = delete;
  auto operator=(StoppedClock&&) -> StoppedClock& = delete;
  ~StoppedClock();

  void Advance(std::chrono::milliseconds duration);
  [[nodiscard]] auto Now() const -> std::chrono::milliseconds;
};

}  // namespace smolqlite::fuzz

#endif  // SMOLQLITE_FUZZ_CLOCK_HPP
