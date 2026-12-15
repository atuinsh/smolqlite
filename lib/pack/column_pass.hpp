#ifndef SMOLQLITE_PACK_COLUMN_PASS_HPP
#define SMOLQLITE_PACK_COLUMN_PASS_HPP

#include <chrono>
#include <compare>
#include <cstdint>

#include "column_dictionary.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"

namespace sqlextpp {
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {
class ChunkCache;
}  // namespace smolqlite

namespace smolqlite::pack {

/// State shared by inline packing and all promotions of one column.
struct ColumnPass {
  tables::Merged Merged;
  tables::Chunks Chunks;
  tables::Dead Dead;
  ColumnDictionary Dictionary;
  ChunkCache& Cache;
  sqlextpp::TextEncoding Encoding;
  std::chrono::steady_clock::time_point Deadline;

  [[nodiscard]] auto Expired() const -> bool {
    return std::chrono::steady_clock::now() >= Deadline;
  }
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_COLUMN_PASS_HPP
