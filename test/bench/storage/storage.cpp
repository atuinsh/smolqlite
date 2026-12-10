#include <CLI/CLI.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"

namespace {

using smolqlite::sqlutils::Db;

constexpr std::size_t kBytesPerKib = 1024;

constexpr auto Tier(std::size_t chunkSizeKib, std::int8_t level) -> Db::Tier {
  return {
      .IdleTime = std::chrono::milliseconds::zero(),
      .ChunkSizeBytes = chunkSizeKib * kBytesPerKib,
      .Level = level,
  };
}

constexpr std::array kTiers = {
    Tier(16, 3),
    Tier(64, 3),
    Tier(256, 3),
    Tier(256, 19),
};

struct Layout {
  std::string Name;
  std::string_view Stored = "body"; /*!< What to store for an entry. */
  std::string_view Same = Db::kSameBody;
  std::optional<Db::Tier> Merged = std::nullopt;

  [[nodiscard]] static auto Smolqlite(const Db::Tier& tier) -> Layout {
    return {
        .Name = std::format("smolqlite, {} KiB, level {}",
                            tier.ChunkSizeBytes / kBytesPerKib, tier.Level),
        .Merged = tier,
    };
  }
};

auto Layouts() -> std::vector<Layout> {
  std::vector<Layout> layouts = {
      {.Name = "plain"},
      {
          .Name = "zstd per row, level 3",
          .Stored = "zstd(CAST(body AS BLOB), 3)",
          .Same = "unzstd(actual.body) IS CAST(expected.body AS BLOB)",
      },
  };
  layouts.append_range(kTiers | std::views::transform(&Layout::Smolqlite));
  return layouts;
}

/// The size of the database if it were a file.
auto FileBytes(const Db& db) -> std::int64_t {
  return db.Int(
      "SELECT page_count * page_size FROM pragma_page_count, pragma_page_size");
}

struct Size {
  std::int64_t Packed;
  std::int64_t Vacuumed;
};

void Attach(const Db& db, const std::filesystem::path& dataset) {
  static_cast<void>(sqlextpp::Sqlite3{db.Get()}
                        .Prepare("ATTACH ?1 AS dataset")
                        .Bind(dataset.native())
                        .Step());
}

void PackAll(const Db& db) {
  std::int64_t before = 0;
  std::int64_t chunks = 0;
  do {
    before = chunks;
    db.Service();
    chunks = db.Int("SELECT count(*) FROM _smolqlite_1_chunks");
  } while (chunks != before);
}

/// @throws std::runtime_error unless every entry reads back unchanged.
auto Measure(const std::filesystem::path& dataset, const Layout& layout)
    -> Size {
  const Db db;
  Attach(db, dataset);
  db.CreateTable("stored");
  db.Exec(std::format("INSERT INTO stored SELECT grp, ord, {} FROM entries",
                      layout.Stored)
              .c_str());
  if (layout.Merged) {
    db.Merge("stored", {*layout.Merged});
    PackAll(db);
  }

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

void Report(const std::filesystem::path& dataset) {
  const Db db;
  Attach(db, dataset);
  std::println("{}: {} rows in {} groups, {:.1f} MiB of bodies",
               dataset.stem().native(), db.Int("SELECT count(*) FROM entries"),
               db.Int("SELECT count(DISTINCT grp) FROM entries"),
               Mib(db.Int("SELECT sum(octet_length(body)) FROM entries")));
  std::println("  {:<30}{:>12}{:>12}{:>10}", "file size, MiB", "as packed",
               "vacuumed", "smaller");

  std::optional<std::int64_t> plain;
  for (const Layout& layout : Layouts()) {
    const Size size = Measure(dataset, layout);
    plain = plain.value_or(size.Vacuumed);
    std::println(
        "  {:<30}{:>12.2f}{:>12.2f}{:>9.2f}x", layout.Name, Mib(size.Packed),
        Mib(size.Vacuumed),
        static_cast<double>(*plain) / static_cast<double>(size.Vacuumed));
    std::fflush(stdout);
  }
  std::println();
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
    CLI11_PARSE(app, argc, argv);

    for (const auto& dataset : datasets) {
      Report(dataset);
    }
  } catch (const std::exception& err) {
    std::fputs(err.what(), stderr);
    std::fputc('\n', stderr);
    return 1;
  }

  return 0;
}
