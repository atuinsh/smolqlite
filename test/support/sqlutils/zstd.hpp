#ifndef SMOLQLITE_SQLUTILS_ZSTD_HPP
#define SMOLQLITE_SQLUTILS_ZSTD_HPP

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "sqlextpp/functions.hpp"

namespace smolqlite::sqlutils {

struct Zstd {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "zstd";

  auto operator()(std::optional<std::span<const std::byte>> blob,
                  int level) const -> std::optional<std::vector<std::byte>>;
};

struct Unzstd {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "unzstd";

  auto operator()(std::optional<std::span<const std::byte>> frame) const
      -> std::optional<std::vector<std::byte>>;
};

}  // namespace smolqlite::sqlutils

#endif
