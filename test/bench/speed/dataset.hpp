#ifndef SMOLQLITE_BENCH_SPEED_DATASET_HPP
#define SMOLQLITE_BENCH_SPEED_DATASET_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"

namespace smolqlite::bench {

struct Source {
  std::string_view Name;
  std::string_view Variable;
};

inline constexpr Source kTranscripts = {
    .Name = "transcripts",
    .Variable = "SMOLQLITE_TRANSCRIPTS",
};
inline constexpr Source kChat = {.Name = "chat", .Variable = "SMOLQLITE_CHAT"};
inline constexpr Source kBlobs = {
    .Name = "blobs",
    .Variable = "SMOLQLITE_BLOBS",
};

struct Table {
  std::string_view Name;
  std::string_view Writable;
};

inline constexpr Table kPlain = {.Name = "plain", .Writable = "body"};
inline constexpr Table kSmolqlite = {
    .Name = "smolqlite",
    .Writable = "body_inline",
};

struct Row {
  std::int64_t Ord;
  std::variant<std::string, std::vector<std::byte>> Body;
};

class Dataset final {
 public:
  static constexpr std::array kTables = {kPlain, kSmolqlite};

  Dataset(const Source& source, const sqlutils::Db::Tier& tier);

  [[nodiscard]] static auto Packed(const Source& source,
                                   const sqlutils::Db::Tier& tier)
      -> const Dataset&;

  void Pack() const;

  [[nodiscard]] auto Connection() const -> sqlextpp::Sqlite3;

  [[nodiscard]] auto Prepare(std::string_view sql) const -> sqlextpp::Query;

  [[nodiscard]] auto Rows(std::int64_t grp) const -> std::vector<Row>;

  [[nodiscard]] auto Unpacked() const -> std::int64_t;

  [[nodiscard]] auto PackAgain() const -> std::int64_t;

  [[nodiscard]] auto Mismatches() const -> std::optional<std::string>;

  [[nodiscard]] auto MiddleGroup() const noexcept -> std::int64_t;

  [[nodiscard]] auto MiddleOrd() const noexcept -> std::int64_t;

 private:
  sqlutils::Db db_;
  std::int64_t middle_group_ = 0;
  std::int64_t middle_ord_ = 0;
};

}  // namespace smolqlite::bench

#endif
