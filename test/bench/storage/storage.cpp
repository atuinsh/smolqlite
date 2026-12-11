#include <CLI/CLI.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "smolqlite/fxns/column.hpp"
#include "smolqlite/json.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"
#include "tiers/tiers.hpp"

namespace {

using smolqlite::json::Writer;
using smolqlite::sqlutils::Db;

using smolqlite::bench::kBytesPerKib;
using smolqlite::bench::kTiers;

constexpr auto kDefaults = smolqlite::fxns::MergeColumn::Options::kDefaultTiers;
constexpr std::array kPromotionTiers{
    kDefaults.front(),
    kDefaults.back(),
    Db::Tier{std::chrono::days{30}, 4UZ * 1024 * 1024, 19},
};

struct Layout {
  std::string Name;
  std::string_view Kind = "plain";
  std::string_view Stored = "body";
  std::string_view Same = Db::kSameBody;
  std::optional<Db::Tier> Merged = std::nullopt;

  [[nodiscard]] static auto Smolqlite(const Db::Tier& tier) -> Layout {
    return {
        .Name = std::format("smolqlite, {} KiB, level {}",
                            tier.ChunkSizeBytes() / kBytesPerKib, tier.Level()),
        .Kind = "smolqlite",
        .Merged = tier,
    };
  }
};

auto Layouts() -> std::vector<Layout> {
  std::vector<Layout> layouts = {
      {.Name = "plain"},
      {
          .Name = "zstd per row, level 3",
          .Kind = "zstd_per_row",
          .Stored = "zstd(CAST(body AS BLOB), 3)",
          .Same = "unzstd(actual.body) IS CAST(expected.body AS BLOB)",
      },
  };
  layouts.append_range(kTiers | std::views::transform(&Layout::Smolqlite));
  return layouts;
}

auto FileBytes(const Db& db) -> std::int64_t {
  return db.Int(
      "SELECT page_count * page_size FROM pragma_page_count, pragma_page_size");
}

struct Size {
  std::int64_t Packed;
  std::int64_t Vacuumed;
};

void Attach(const Db& db, const std::filesystem::path& dataset) {
  sqlextpp::Sqlite3{db.Get()}
      .Prepare("ATTACH ?1 AS dataset")
      .Open(dataset.native())
      .Exec();
}

void PackThrough(const Db& db, std::size_t tier) {
  constexpr auto kInline =
      "SELECT count(*) FROM stored WHERE body_inline IS NOT x'' "
      "AND typeof(body_inline) IN ('text', 'blob')";
  constexpr auto kBelowTier =
      "SELECT count(*) FROM _smolqlite_1_chunks WHERE tier < {}";
  const auto remaining =
      tier == 0 ? std::string{kInline} : std::format(kBelowTier, tier);
  auto pending = db.Int(remaining);
  while (pending > 0) {
    // A pass without writes since the last one is skipped, and rows left inline
    // before a dictionary was trained are due again.
    db.Exec("UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms");
    db.Service();
    const auto next = db.Int(remaining);
    // Rows that a chunk would not shrink stay inline.
    if (next == pending && tier == 0) {
      return;
    }
    if (next >= pending) {
      throw std::runtime_error{std::format("no progress toward tier {}", tier)};
    }
    pending = next;
  }
}

void Load(const Db& db, const std::filesystem::path& dataset,
          std::string_view stored = "body") {
  Attach(db, dataset);
  db.Exec("CREATE TEMP TABLE entries AS SELECT * FROM dataset.entries");
  db.Exec("DETACH dataset");
  db.CreateTable("stored");
  db.Exec(
      std::format("INSERT INTO stored SELECT grp, ord, {} FROM entries", stored)
          .c_str());
}

auto Measure(const Db& db, const Layout& layout) -> Size {
  const std::int64_t packed = FileBytes(db);
  db.Exec("VACUUM");
  const Size size = {.Packed = packed, .Vacuumed = FileBytes(db)};

  if (const auto keys = db.Mismatches("entries", "stored", layout.Same)) {
    throw std::runtime_error{
        std::format("{} changed the entries {}", layout.Name, *keys)};
  }

  return size;
}

auto Mib(std::int64_t bytes) -> double {
  constexpr double kBytesPerMib = 1024 * 1024;
  return static_cast<double>(bytes) / kBytesPerMib;
}

auto Bytes(Writer& writer, std::int64_t bytes) -> Writer::Value {
  return writer.Number(static_cast<std::uint64_t>(bytes));
}

auto LayoutJson(Writer& writer, const Layout& layout, const Size& size)
    -> Writer::Value {
  if (!layout.Merged) {
    return writer.Object({
        {"kind", writer.String(layout.Kind)},
        {"packed_bytes", Bytes(writer, size.Packed)},
        {"vacuumed_bytes", Bytes(writer, size.Vacuumed)},
    });
  }

  const Db::Tier& tier = *layout.Merged;
  return writer.Object({
      {"kind", writer.String(layout.Kind)},
      {"chunk_size_bytes", writer.Number(tier.ChunkSizeBytes())},
      {"level", writer.Number(static_cast<std::uint64_t>(tier.Level()))},
      {"packed_bytes", Bytes(writer, size.Packed)},
      {"vacuumed_bytes", Bytes(writer, size.Vacuumed)},
  });
}

auto MeasurePromotions(const std::filesystem::path& dataset, Writer& writer)
    -> Writer::Value {
  const Db db;
  Load(db, dataset);
  db.Merge("stored", std::ranges::to<std::vector>(kPromotionTiers));
  db.Service();

  std::vector<Writer::Value> stages;
  std::chrono::milliseconds elapsed{};
  std::ranges::for_each(
      std::views::enumerate(kPromotionTiers), [&](const auto& stage) -> void {
        const auto& [index, tier] = stage;
        const auto delta = tier.IdleTime() - elapsed;
        db.Exec(
            std::format(
                "UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - {0};"
                "UPDATE _smolqlite_1_chunks SET idle_since_ms = idle_since_ms "
                "- {0}",
                delta.count())
                .c_str());
        elapsed = tier.IdleTime();

        PackThrough(db, static_cast<std::size_t>(index));
        const auto chunks = db.Int("SELECT count(*) FROM _smolqlite_1_chunks");
        if (db.Int(std::format(
                "SELECT count(*) FROM _smolqlite_1_chunks WHERE tier != {}",
                index)) != 0) {
          throw std::runtime_error{
              std::format("expected all chunks in tier {}", index),
          };
        }
        const auto layout = Layout::Smolqlite(tier);
        const auto size = Measure(db, layout);
        std::println(
            "  tier {}: {} KiB, level {}, {} chunks, {:.2f} MiB vacuumed",
            index, tier.ChunkSizeBytes() / kBytesPerKib, tier.Level(), chunks,
            Mib(size.Vacuumed));
        std::fflush(stdout);
        stages.push_back(writer.Object({
            {
                "idle_time_ms",
                writer.Number(static_cast<std::uint64_t>(elapsed.count())),
            },
            {"chunk_size_bytes", writer.Number(tier.ChunkSizeBytes())},
            {"level", writer.Number(static_cast<std::uint64_t>(tier.Level()))},
            {"chunks", writer.Number(static_cast<std::uint64_t>(chunks))},
            {"packed_bytes", Bytes(writer, size.Packed)},
            {"vacuumed_bytes", Bytes(writer, size.Vacuumed)},
        }));
      });
  return writer.Array(stages);
}

auto Report(const std::filesystem::path& dataset, Writer& writer)
    -> Writer::Value {
  const Db db;
  Attach(db, dataset);
  std::println("{}: {} rows in {} groups, {:.1f} MiB of bodies",
               dataset.stem().native(), db.Int("SELECT count(*) FROM entries"),
               db.Int("SELECT count(DISTINCT grp) FROM entries"),
               Mib(db.Int("SELECT sum(octet_length(body)) FROM entries")));
  std::println("  {:<30}{:>12}{:>12}{:>10}", "file size, MiB", "as packed",
               "vacuumed", "smaller");

  std::optional<std::int64_t> plain;
  std::vector<Writer::Value> layouts;
  std::ranges::for_each(Layouts(), [&](const Layout& layout) -> void {
    const Db stored;
    Load(stored, dataset, layout.Stored);
    if (layout.Merged) {
      stored.Merge("stored", {*layout.Merged});
      PackThrough(stored, 0);
    }
    const Size size = Measure(stored, layout);
    layouts.push_back(LayoutJson(writer, layout, size));
    plain = plain.value_or(size.Vacuumed);
    std::println(
        "  {:<30}{:>12.2f}{:>12.2f}{:>9.2f}x", layout.Name, Mib(size.Packed),
        Mib(size.Vacuumed),
        static_cast<double>(*plain) / static_cast<double>(size.Vacuumed));
    std::fflush(stdout);
  });
  const auto tiers = MeasurePromotions(dataset, writer);
  std::println();

  return writer.Object({
      {"name", writer.String(dataset.stem().native())},
      {"layouts", writer.Array(layouts)},
      {"tiers", tiers},
  });
}

void WriteJson(const std::filesystem::path& path, std::string_view json) {
  std::ofstream out{path};
  out << json;
  out.close();
  if (!out) {
    throw std::runtime_error{std::format("cannot write {}", path.native())};
  }
}

}  // namespace

auto main(int argc, const char* const* argv) -> int {
  try {
    CLI::App app{"Measure how much smaller smolqlite makes a database."};
    std::vector<std::filesystem::path> datasets;
    app.add_option("dataset", datasets,
                   "SQLite files with a table `entries (grp, ord, body)`")
        ->required()
        ->check(CLI::ExistingFile);
    std::optional<std::filesystem::path> json;
    app.add_option("--json", json, "Also write the sizes to this file as JSON");
    CLI11_PARSE(app, argc, argv);

    Writer writer;
    std::vector<Writer::Value> reports;
    reports.reserve(datasets.size());
    std::ranges::for_each(datasets,
                          [&](const std::filesystem::path& dataset) -> void {
                            reports.push_back(Report(dataset, writer));
                          });
    if (json) {
      WriteJson(*json, writer.Write(writer.Object({
                           {"datasets", writer.Array(reports)},
                       })));
    }
  } catch (const std::exception& err) {
    std::fputs(err.what(), stderr);
    std::fputc('\n', stderr);
    return 1;
  }

  return 0;
}
