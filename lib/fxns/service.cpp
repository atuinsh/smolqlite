#include <chrono>
#include "serrvice.hpp"

namespace sqlmerg::fxns {

auto Service::operator()(std::uint16_t timeoutMs) const noexcept
    -> std::string_view {
  const auto timeout = std::chrono::milliseconds{timeoutMs};
}

}  // namespace sqlmerg::fxns
