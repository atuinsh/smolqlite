#include "fuzz/clock.hpp"

// IWYU pragma: no_include <bits/types/sigset_t.h>
// IWYU pragma: no_include <sys/_types/_sigset_t.h>
// IWYU pragma: no_include <sys/signal.h>
#include <chrono>
#include <csignal>
#include <ctime>
#include <ratio>

namespace smolqlite::fuzz {

namespace {

// 2030-01-01, so a checkpoint made with the real clock stands out.
constexpr std::chrono::milliseconds kStart{1'893'456'000'000};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
bool stopped = false;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::chrono::milliseconds time_now = kStart;

// libFuzzer's alarm handler reads the same clock, and would take the time that
// a harness skips for a hang.
void HoldAlarms(bool hold) {
  sigset_t alarms{};
  sigemptyset(&alarms);
  sigaddset(&alarms, SIGALRM);
  pthread_sigmask(hold ? SIG_BLOCK : SIG_UNBLOCK, &alarms, nullptr);
}

}  // namespace

StoppedClock::StoppedClock() {
  HoldAlarms(true);
  stopped = true;
  time_now = kStart;
}

StoppedClock::~StoppedClock() {
  stopped = false;
  HoldAlarms(false);
}

void StoppedClock::Advance(std::chrono::milliseconds duration) {
  time_now += duration;
}

auto StoppedClock::Now() const -> std::chrono::milliseconds {
  return time_now;
}

}  // namespace smolqlite::fuzz

// The linker prefers this definition over the one in libc++, which gives the
// harnesses a clock without a hook in smolqlite.
// NOLINTNEXTLINE(cert-dcl58-cpp,bugprone-std-namespace-modification)
auto std::chrono::system_clock::now() noexcept -> time_point {
  if (smolqlite::fuzz::stopped) {
    return time_point{duration_cast<duration>(smolqlite::fuzz::time_now)};
  }

  std::timespec now{};
  static_cast<void>(std::timespec_get(&now, TIME_UTC));
  return time_point{
      duration_cast<duration>(seconds{now.tv_sec} + nanoseconds{now.tv_nsec})};
}
