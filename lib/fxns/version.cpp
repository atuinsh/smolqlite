#include "version.hpp"

namespace smolqlite::fxns {

constexpr auto kVersionStr = "0.1.0";
// TODO(markovejnovic): remove
[[maybe_unused]] constexpr auto kVersionNum = 0'000'001'000;

auto Version::operator()() const noexcept -> std::string_view {
  return kVersionStr;
}

}  // namespace smolqlite::fxns
