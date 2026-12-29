#ifndef SMOLQLITE_PACK_COLUMN_DICTIONARY_HPP
#define SMOLQLITE_PACK_COLUMN_DICTIONARY_HPP

#include <cstddef>
#include <optional>

#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "smolqlite/tables/dictionaries.hpp"

namespace smolqlite::tables {
class Chunks;
}  // namespace smolqlite::tables

namespace smolqlite::pack {

/// One training decision per column pass, shared by every destination tier.
class ColumnDictionary {
 public:
  explicit ColumnDictionary(tables::Dictionaries dictionaries)
      : dictionaries_(dictionaries) {}

  [[nodiscard]] auto ForWrite(const tables::Chunks& chunks)
      -> const std::optional<ZstdDictionary>&;

  void DropUnused(const tables::Chunks& chunks);
  void Removed(std::size_t bytes);

  /// Returns whether the write was the one that trained a dictionary.
  [[nodiscard]] auto Wrote(const tables::Chunks& chunks, std::size_t bytes)
      -> bool;

  /// Whether a dictionary was trained during this pass.
  [[nodiscard]] auto Trained() const noexcept -> bool { return trained_; }

 private:
  tables::Dictionaries dictionaries_;
  std::optional<ZstdDictionary> dictionary_;
  bool loaded_ = false;
  bool trained_ = false;
  std::optional<std::size_t> bytes_until_training_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_COLUMN_DICTIONARY_HPP
