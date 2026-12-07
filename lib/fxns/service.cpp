#include "service.hpp"
#include <chrono>

namespace sqlmerg::fxns {

void Service::operator()(std::uint16_t timeoutMs) const {
  [[maybe_unused]] const auto timeout = std::chrono::milliseconds{timeoutMs};
}

}  // namespace sqlmerg::fxns
