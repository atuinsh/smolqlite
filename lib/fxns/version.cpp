#include "version.hpp"

namespace smolqlite::fxns {

constexpr auto kVersionStr = "0.1.1";
// TODO(markovejnovic): remove
[[maybe_unused]] constexpr auto kVersionNum = 0'000'001'001;

auto Version::operator()() const noexcept -> std::string_view {
  return kVersionStr;
}

}  // namespace smolqlite::fxns
