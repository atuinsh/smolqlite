#ifndef SMOLQLITE_E2E_EXTENSION_HPP
#define SMOLQLITE_E2E_EXTENSION_HPP

#include "sqlextpp/testing/db.hpp"

namespace smolqlite::e2e {

/// Load the built extension, from `$SMOLQLITE_EXTENSION`, into `db`.
void LoadExtension(const sqlextpp::testing::Db& db);

}  // namespace smolqlite::e2e

#endif  // SMOLQLITE_E2E_EXTENSION_HPP
