#ifndef SMOLQLITE_BENCH_SPEED_TRANSCRIPTS_HPP
#define SMOLQLITE_BENCH_SPEED_TRANSCRIPTS_HPP

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/sql3/query.hpp"
#include "sqlutils/db.hpp"

namespace smolqlite::bench {

struct Table {
  std::string_view Name;
  std::string_view Writable;
};

inline constexpr Table kPlain = {.Name = "plain", .Writable = "body"};
inline constexpr Table kSmolqlite = {
    .Name = "smolqlite",
    .Writable = "body_inline",
};

struct Message {
  std::int64_t Ord;
  std::string Body;
};

class Transcripts final {
 public:
  static constexpr std::array kTables = {kPlain, kSmolqlite};

  Transcripts();

  [[nodiscard]] static auto Packed() -> const Transcripts&;

  void Pack() const;

  [[nodiscard]] auto Prepare(std::string_view sql) const -> sqlextpp::Query;

  [[nodiscard]] auto Messages(std::int64_t grp) const -> std::vector<Message>;

  [[nodiscard]] auto Unpacked() const -> std::int64_t;

  [[nodiscard]] auto Mismatches() const -> std::optional<std::string>;

 private:
  sqlutils::Db db_;
};

}  // namespace smolqlite::bench

#endif
