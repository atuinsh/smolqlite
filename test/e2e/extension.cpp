#include "e2e/extension.hpp"

#include <cstdlib>
#include <stdexcept>

#include "sqlextpp/testing/db.hpp"

namespace smolqlite::e2e {

void LoadExtension(const sqlextpp::testing::Db& db) {
  const char* const path = std::getenv("SMOLQLITE_EXTENSION");
  if (path == nullptr) {
    throw std::runtime_error{
        "SMOLQLITE_EXTENSION is not set; run with `buck2 test //:e2e`"};
  }

  db.Load(path, "sqlite3_smolqlite_init");
}

}  // namespace smolqlite::e2e
