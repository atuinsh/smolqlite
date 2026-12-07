#include "service.hpp"
#include <chrono>

namespace smolqlite::fxns {

void Service::operator()(std::uint16_t timeoutMs) const {
  [[maybe_unused]] const auto timeout = std::chrono::milliseconds{timeoutMs};
}

}  // namespace smolqlite::fxns
