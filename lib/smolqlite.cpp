#include "smolqlite.hpp"
#include "sqlextpp/sqlextpp.hpp"

SQLITE_EXTENSION_INIT1

SQLEXTPP(smolqlite, smolqlite::Extension);
