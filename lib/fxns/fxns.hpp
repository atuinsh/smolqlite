#ifndef SQLITE3_MERGE_FXNS_FXNS_HPP
#define SQLITE3_MERGE_FXNS_FXNS_HPP

#include "column.hpp"
#include "priv/read.hpp"
#include "service.hpp"
#include "version.hpp"

namespace sqlmerg {

using Functions = sqlextpp::Functions<fxns::Version, fxns::MergeColumn,
                                      fxns::Service, fxns::priv::Read>;

}  // namespace sqlmerg

#endif  // SQLITE3_MERGE_FXNS_FXNS_HPP
