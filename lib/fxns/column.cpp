#include "column.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../json.hpp"
#include "sqlextpp/exception.hpp"

namespace smolqlite::fxns {

namespace {

constexpr std::string_view kGroup = "group";
constexpr std::string_view kOrder = "order";
constexpr std::string_view kCounter = "counter";
constexpr std::string_view kTiers = "tiers";
constexpr std::array kOptionKeys = {kGroup, kOrder, kCounter, kTiers};

constexpr std::string_view kIdleTimeMs = "idle_time_ms";
constexpr std::string_view kChunkSizeBytes = "chunk_size_bytes";
constexpr std::string_view kLevel = "level";
constexpr std::array kTierKeys = {kIdleTimeMs, kChunkSizeBytes, kLevel};

constexpr auto kMaxIdleTimeMs =
    static_cast<std::uint64_t>(std::chrono::milliseconds::max().count());

}  // namespace

auto MergeColumn::OptionsView::FromJson(std::string_view json) -> OptionsView {
  const auto check_name = [](std::string name,
                             std::string_view path) -> std::string {
    if (name.empty()) {
      throw json::Error{path, "must not be empty"};
    }

    if (name.contains('\0')) {
      throw json::Error{path, "must not contain a NUL character"};
    }

    return name;
  };

  const auto read_name = [&check_name](const json::Object& object,
                                       std::string_view key) -> std::string {
    return check_name(object.Field<std::string>(key), object.Path(key));
  };

  const auto read_bounded = [](const json::Object& object, std::string_view key,
                               std::uint64_t min,
                               std::uint64_t max) -> std::uint64_t {
    const auto value = object.Field<std::uint64_t>(key);
    if (value < min || value > max) {
      throw json::Error{
          object.Path(key),
          std::format("expected between {} and {}, got {}", min, max, value),
      };
    }

    return value;
  };

  const auto read_tier = [&read_bounded](const json::Object& object) -> Tier {
    object.RejectUnknownKeys(kTierKeys);
    return {
        .IdleTime =
            std::chrono::milliseconds{
                static_cast<std::chrono::milliseconds::rep>(
                    read_bounded(object, kIdleTimeMs, 0, kMaxIdleTimeMs))},
        .ChunkSizeBytes = static_cast<std::size_t>(read_bounded(
            object, kChunkSizeBytes, Tier::kMinSizeBytes, Tier::kMaxSizeBytes)),
        .Level = static_cast<std::int8_t>(
            read_bounded(object, kLevel, Tier::kMinLevel, Tier::kMaxLevel)),
    };
  };

  const auto read_tiers =
      [&read_tier](const json::Array& array) -> std::vector<Tier> {
    if (array.Size() == 0 || array.Size() > kMaxTiers) {
      throw json::Error{
          array.Path(),
          std::format("expected between 1 and {} entries, got {}", kMaxTiers,
                      array.Size()),
      };
    }

    const auto objects =
        array | std::views::transform(&json::Value::As<json::Object>);
    auto tiers = objects | std::views::transform(read_tier) |
                 std::ranges::to<std::vector>();
    for (const auto& [previous, current] :
         std::views::zip(objects, tiers) | std::views::pairwise) {
      const auto& [previous_object, previous_tier] = previous;
      const auto& [object, tier] = current;
      if (tier.IdleTime <= previous_tier.IdleTime) {
        throw json::Error{
            object.Path(kIdleTimeMs),
            std::format("expected more than {} ({}), got {}",
                        previous_object.Path(kIdleTimeMs),
                        previous_tier.IdleTime.count(), tier.IdleTime.count()),
        };
      }

      if (tier.ChunkSizeBytes < previous_tier.ChunkSizeBytes) {
        throw json::Error{
            object.Path(kChunkSizeBytes),
            std::format("expected at least {} ({}), got {}",
                        previous_object.Path(kChunkSizeBytes),
                        previous_tier.ChunkSizeBytes, tier.ChunkSizeBytes),
        };
      }
    }

    return tiers;
  };

  try {
    const json::Document doc = json::Document::Parse(json);
    const auto root = doc.Root<json::Object>();
    root.RejectUnknownKeys(kOptionKeys);

    OptionsView options;
    options.Group = read_name(root, kGroup);
    options.Order = read_name(root, kOrder);
    if (auto counter = root.Field<std::optional<std::string>>(kCounter)) {
      options.Counter = check_name(std::move(*counter), root.Path(kCounter));
    }

    if (const auto tiers = root.Field<std::optional<json::Array>>(kTiers)) {
      options.Tiers = read_tiers(*tiers);
    }

    return options;
  } catch (const json::Error& err) {
    throw sqlextpp::exception::InvalidFunctionArgument{kName, "options_json",
                                                       err.what()};
  }
}

auto MergeColumn::operator()(std::string_view /*table*/,
                             std::string_view /*column*/,
                             std::string_view /*options_json*/
) const -> std::string_view {
  // TODO(markovejnovic): implement
  return "";
}

}  // namespace smolqlite::fxns
