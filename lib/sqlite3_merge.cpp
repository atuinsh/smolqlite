#include "sqlite3_merge.hpp"
#include "sqlextpp/sqlextpp.hpp"

SQLITE_EXTENSION_INIT1

SQLEXTPP(sqlitemerge, sqlmerg::Sql3Pack);
