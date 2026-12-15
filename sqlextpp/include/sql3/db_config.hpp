#ifndef SQLEXTPP_SQL3_DB_CONFIG_HPP
#define SQLEXTPP_SQL3_DB_CONFIG_HPP

#include <sqlite3ext.h>
#include <concepts>

namespace sqlextpp {

template <typename T>
  requires std::same_as<T, bool> || std::same_as<T, int>
struct DbConfigKey {
  int Option;
};

namespace db_config {

inline constexpr DbConfigKey<bool> kEnableFkey{SQLITE_DBCONFIG_ENABLE_FKEY};
inline constexpr DbConfigKey<bool> kEnableTrigger{
    SQLITE_DBCONFIG_ENABLE_TRIGGER,
};
inline constexpr DbConfigKey<bool> kEnableFts3Tokenizer{
    SQLITE_DBCONFIG_ENABLE_FTS3_TOKENIZER,
};
inline constexpr DbConfigKey<bool> kEnableLoadExtension{
    SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION,
};
inline constexpr DbConfigKey<bool> kNoCkptOnClose{
    SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE,
};
inline constexpr DbConfigKey<bool> kEnableQpsg{SQLITE_DBCONFIG_ENABLE_QPSG};
inline constexpr DbConfigKey<bool> kTriggerEqp{SQLITE_DBCONFIG_TRIGGER_EQP};
inline constexpr DbConfigKey<bool> kResetDatabase{
    SQLITE_DBCONFIG_RESET_DATABASE,
};
inline constexpr DbConfigKey<bool> kDefensive{SQLITE_DBCONFIG_DEFENSIVE};
inline constexpr DbConfigKey<bool> kWritableSchema{
    SQLITE_DBCONFIG_WRITABLE_SCHEMA,
};
inline constexpr DbConfigKey<bool> kLegacyAlterTable{
    SQLITE_DBCONFIG_LEGACY_ALTER_TABLE,
};
inline constexpr DbConfigKey<bool> kDqsDml{SQLITE_DBCONFIG_DQS_DML};
inline constexpr DbConfigKey<bool> kDqsDdl{SQLITE_DBCONFIG_DQS_DDL};
inline constexpr DbConfigKey<bool> kEnableView{SQLITE_DBCONFIG_ENABLE_VIEW};
inline constexpr DbConfigKey<bool> kLegacyFileFormat{
    SQLITE_DBCONFIG_LEGACY_FILE_FORMAT,
};
inline constexpr DbConfigKey<bool> kTrustedSchema{
    SQLITE_DBCONFIG_TRUSTED_SCHEMA,
};
inline constexpr DbConfigKey<bool> kStmtScanstatus{
    SQLITE_DBCONFIG_STMT_SCANSTATUS,
};
inline constexpr DbConfigKey<bool> kReverseScanorder{
    SQLITE_DBCONFIG_REVERSE_SCANORDER,
};
#ifdef SQLITE_DBCONFIG_ENABLE_ATTACH_CREATE
inline constexpr DbConfigKey<bool> kEnableAttachCreate{
    SQLITE_DBCONFIG_ENABLE_ATTACH_CREATE,
};
#endif
#ifdef SQLITE_DBCONFIG_ENABLE_ATTACH_WRITE
inline constexpr DbConfigKey<bool> kEnableAttachWrite{
    SQLITE_DBCONFIG_ENABLE_ATTACH_WRITE,
};
#endif
#ifdef SQLITE_DBCONFIG_ENABLE_COMMENTS
inline constexpr DbConfigKey<bool> kEnableComments{
    SQLITE_DBCONFIG_ENABLE_COMMENTS,
};
#endif
#ifdef SQLITE_DBCONFIG_FP_DIGITS
inline constexpr DbConfigKey<int> kFpDigits{SQLITE_DBCONFIG_FP_DIGITS};
#endif

}  // namespace db_config

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_DB_CONFIG_HPP
