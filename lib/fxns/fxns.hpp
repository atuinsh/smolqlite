#ifndef SMOLQLITE_FXNS_FXNS_HPP
#define SMOLQLITE_FXNS_FXNS_HPP

#include "column.hpp"
#include "priv/read.hpp"
#include "service.hpp"
#include "sqlextpp/functions.hpp"
#include "version.hpp"

namespace smolqlite {

using Functions = sqlextpp::Functions<fxns::Version, fxns::MergeColumn,
                                      fxns::Service, fxns::priv::Read>;

}  // namespace smolqlite

#endif  // SMOLQLITE_FXNS_FXNS_HPP
