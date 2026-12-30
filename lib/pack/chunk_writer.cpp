#include "chunk_writer.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <utility>

#include "chunk_builder.hpp"
#include "column_dictionary.hpp"
#include "column_pass.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "smolqlite/tables/merged.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

void ChunkWriter::Write(const sqlextpp::AnyValue& group,
                        const ChunkBuilder& builder) {
  UseDictionary();
  auto chunk = builder.Build();
  const auto data = chunk.Encode(zstd_);
  Insert(group, builder, std::move(chunk), data);
}

auto ChunkWriter::WriteIfSmaller(const sqlextpp::AnyValue& group,
                                 const ChunkBuilder& builder) -> bool {
  UseDictionary();
  auto chunk = builder.Build();
  const auto data = chunk.Encode(zstd_);
  if (data.size() >= builder.ValueBytes()) {
    return false;
  }

  Insert(group, builder, std::move(chunk), data);
  return true;
}

void ChunkWriter::UseDictionary() {
  if (using_dictionary_) {
    return;
  }

  if (const auto& dictionary = pass_.Dictionary.ForWrite(pass_.Chunks)) {
    zstd_.CompressWith(*dictionary);
    using_dictionary_ = true;
  }
}

void ChunkWriter::Insert(const sqlextpp::AnyValue& group,
                         const ChunkBuilder& builder, Chunk chunk,
                         std::span<const std::byte> data) {
  const auto chunk_id = pass_.ChunkQueries().Insert({
      .Group = group,
      .Orders = builder.Orders(),
      .Tier = tier_id_,
      .IdleSince = builder.IdleSince(),
      .RowCount = builder.RowCount(),
      .Data = data,
  });

  pass_.Cache.Remember(group, chunk_id, std::move(chunk));

  // Rows that didn't shrink on their own can shrink with a dictionary.
  if (pass_.Dictionary.Wrote(pass_.Chunks, data.size())) {
    pass_.Merged.ForgetTried();
  }
}

}  // namespace smolqlite::pack
