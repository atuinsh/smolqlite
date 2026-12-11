#ifndef SQLEXTPP_SQL3_ENCODED_TEXT_HPP
#define SQLEXTPP_SQL3_ENCODED_TEXT_HPP

#include <sqlite3ext.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace sqlextpp {

enum class TextEncoding : std::uint8_t {
  kUtf8 = SQLITE_UTF8,
  kUtf16le = SQLITE_UTF16LE,
  kUtf16be = SQLITE_UTF16BE,
};

struct EncodedText {
  std::span<const std::byte> Bytes;
  TextEncoding Encoding;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_ENCODED_TEXT_HPP
