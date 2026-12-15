#include "chunk_writer.hpp"

#include <optional>
#include <span>
#include <utility>

#include "chunk_builder.hpp"
#include "column_dictionary.hpp"
#include "column_pass.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

void ChunkWriter::Write(const sqlextpp::AnyValue& group,
                        const ChunkBuilder& builder) {
  if (!using_dictionary_) {
    if (const auto& dictionary = pass_.Dictionary.ForWrite(pass_.Chunks)) {
      zstd_.CompressWith(*dictionary);
      using_dictionary_ = true;
    }
  }

  auto chunk = builder.Build();
  const auto data = chunk.Encode(zstd_);

  const auto chunk_id = pass_.Chunks.Insert({
      .Group = group,
      .Orders = builder.Orders(),
      .Tier = tier_id_,
      .IdleSince = builder.IdleSince(),
      .Data = data,
  });

  pass_.Cache.Remember(group, chunk_id, std::move(chunk));
  pass_.Dictionary.Wrote(pass_.Chunks, data.size());
}

}  // namespace smolqlite::pack
