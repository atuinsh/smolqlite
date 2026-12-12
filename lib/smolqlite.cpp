#include "smolqlite.hpp"

#include <sqlite3ext.h>

#include "sqlextpp/macros.hpp"

SQLITE_EXTENSION_INIT1

SQLEXTPP(smolqlite, smolqlite::Extension);
