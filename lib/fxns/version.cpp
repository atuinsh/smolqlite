#include "version.hpp"

namespace smolqlite::fxns {

constexpr auto kVersionStr = "0.1.3";
// TODO(markovejnovic): remove
[[maybe_unused]] constexpr auto kVersionNum = 0'000'001'003;

auto Version::operator()() const noexcept -> std::string_view {
  return kVersionStr;
}

}  // namespace smolqlite::fxns
