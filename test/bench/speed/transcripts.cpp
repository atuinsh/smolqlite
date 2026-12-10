#include "transcripts.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"

namespace smolqlite::bench {

namespace {

constexpr sqlutils::Db::Tier kTier = {
    .IdleTime = std::chrono::milliseconds::zero(),
    .ChunkSizeBytes = 256UZ * 1024,
    .Level = 3,
};

}  // namespace

Transcripts::Transcripts() {
  const char* const path = std::getenv("SMOLQLITE_TRANSCRIPTS");
  if (path == nullptr) {
    throw std::runtime_error{
        "SMOLQLITE_TRANSCRIPTS is not set; run the target through buck2"};
  }

  static_cast<void>(Prepare("ATTACH ?1 AS dataset").Bind(path).Step());
  for (const Table& table : kTables) {
    db_.CreateTable(table.Name);
    db_.Exec(std::format("INSERT INTO {} SELECT grp, ord, body FROM "
                         "dataset.entries ORDER BY grp, ord",
                         table.Name)
                 .c_str());
  }
  db_.Exec("DETACH dataset");
  db_.Merge("smolqlite", {kTier});
}

auto Transcripts::Packed() -> const Transcripts& {
  static const auto kTranscripts = [] -> std::unique_ptr<const Transcripts> {
    auto transcripts = std::make_unique<const Transcripts>();
    transcripts->Pack();
    if (transcripts->Unpacked() != 0) {
      throw std::logic_error{"smolqlite_service left rows unpacked"};
    }
    if (const auto mismatch = transcripts->Mismatches()) {
      throw std::logic_error{*mismatch};
    }
    return transcripts;
  }();
  return *kTranscripts;
}

void Transcripts::Pack() const {
  db_.Service();
}

auto Transcripts::Prepare(std::string_view sql) const -> sqlextpp::Query {
  return sqlextpp::Sqlite3{db_.Get()}.Prepare(sql);
}

auto Transcripts::Messages(std::int64_t grp) const -> std::vector<Message> {
  auto query =
      Prepare("SELECT ord, body FROM plain WHERE grp = ?1 ORDER BY ord");
  std::vector<Message> messages;
  for (const auto& row : query.Bind(grp).Rows()) {
    messages.push_back({
        .Ord = row.Int(0),
        .Body = std::string{row.Text(1).value_or("")},
    });
  }
  return messages;
}

auto Transcripts::Unpacked() const -> std::int64_t {
  return db_.Int("SELECT count(*) FROM smolqlite WHERE body_inline IS NOT x''");
}

auto Transcripts::Mismatches() const -> std::optional<std::string> {
  return db_.Mismatches("plain", "smolqlite");
}

}  // namespace smolqlite::bench
