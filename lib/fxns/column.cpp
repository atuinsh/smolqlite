#include "column.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../json.hpp"
#include "sqlextpp/exception.hpp"

namespace smolqlite::fxns {

namespace {

using Options = MergeColumn::OptionsView;
using Tier = Options::Tier;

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

auto CheckName(std::string name, std::string_view path) -> std::string {
  if (name.empty()) {
    throw json::Error{path, "must not be empty"};
  }

  if (name.contains('\0')) {
    throw json::Error{path, "must not contain a NUL character"};
  }

  return name;
}

auto ReadName(const json::Object& object, std::string_view key) -> std::string {
  return CheckName(object.Field<std::string>(key), object.Path(key));
}

template <std::uint64_t Min, std::uint64_t Max>
auto ReadBounded(const json::Object& object, std::string_view key)
    -> std::uint64_t {
  const auto value = object.Field<std::uint64_t>(key);
  if (value < Min || value > Max) {
    throw json::Error{
        object.Path(key),
        std::format("expected between {} and {}, got {}", Min, Max, value),
    };
  }

  return value;
}

auto ReadTier(const json::Object& object) -> Tier {
  object.RejectUnknownKeys(kTierKeys);
  return {
      .IdleTime =
          std::chrono::milliseconds{static_cast<std::chrono::milliseconds::rep>(
              ReadBounded<0, kMaxIdleTimeMs>(object, kIdleTimeMs))},
      .ChunkSizeBytes = static_cast<std::size_t>(
          ReadBounded<Tier::kMinSizeBytes, Tier::kMaxSizeBytes>(
              object, kChunkSizeBytes)),
      .Level = static_cast<std::int8_t>(
          ReadBounded<Tier::kMinLevel, Tier::kMaxLevel>(object, kLevel)),
  };
}

void CheckOrder(const json::Object& previous_object, const Tier& previous,
                const json::Object& object, const Tier& tier) {
  if (tier.IdleTime <= previous.IdleTime) {
    throw json::Error{
        object.Path(kIdleTimeMs),
        std::format("expected more than {} ({}), got {}",
                    previous_object.Path(kIdleTimeMs),
                    previous.IdleTime.count(), tier.IdleTime.count()),
    };
  }

  if (tier.ChunkSizeBytes < previous.ChunkSizeBytes) {
    throw json::Error{
        object.Path(kChunkSizeBytes),
        std::format("expected at least {} ({}), got {}",
                    previous_object.Path(kChunkSizeBytes),
                    previous.ChunkSizeBytes, tier.ChunkSizeBytes),
    };
  }
}

auto ReadTiers(const json::Array& array) -> std::vector<Tier> {
  if (array.Size() == 0 || array.Size() > Options::kMaxTiers) {
    throw json::Error{
        array.Path(),
        std::format("expected between 1 and {} entries, got {}",
                    Options::kMaxTiers, array.Size()),
    };
  }

  const std::vector<json::Object> objects = array.Elements<json::Object>();
  std::vector<Tier> tiers;
  tiers.reserve(objects.size());
  for (const json::Object& object : objects) {
    const Tier tier = ReadTier(object);
    if (!tiers.empty()) {
      CheckOrder(objects[tiers.size() - 1], tiers.back(), object, tier);
    }

    tiers.push_back(tier);
  }

  return tiers;
}

}  // namespace

auto MergeColumn::OptionsView::FromJson(std::string_view json) -> OptionsView {
  try {
    const json::Document doc = json::Document::Parse(json);
    const auto root = doc.Root<json::Object>();
    root.RejectUnknownKeys(kOptionKeys);

    OptionsView options;
    options.Group = ReadName(root, kGroup);
    options.Order = ReadName(root, kOrder);
    if (auto counter = root.Field<std::optional<std::string>>(kCounter)) {
      options.Counter = CheckName(std::move(*counter), root.Path(kCounter));
    }

    if (const auto tiers = root.Field<std::optional<json::Array>>(kTiers)) {
      options.Tiers = ReadTiers(*tiers);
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
