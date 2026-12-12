#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "fuzz/connection.hpp"
#include "smolqlite/fxns/column.hpp"
#include "sqlextpp/exception.hpp"

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  using Options = smolqlite::fxns::MergeColumn::Options;

  const std::string_view json{reinterpret_cast<const char*>(data), size};
  std::optional<Options> parsed;
  try {
    parsed = Options::FromJson(json);
  } catch (const sqlextpp::exception::InvalidFunctionArgument&) {
    return 0;
  }

  const std::string written = parsed->ToJson();
  if (Options::FromJson(written) != *parsed) {
    smolqlite::fuzz::Violation("options survive a JSON round trip", written);
  }

  return 0;
}
