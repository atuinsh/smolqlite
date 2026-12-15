#include <fuzzer/FuzzedDataProvider.h>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

#include "fuzz/connection.hpp"
#include "fuzz/memfs.hpp"
#include "fuzz/twin.hpp"

using smolqlite::fuzz::Connection;
using smolqlite::fuzz::Conversion;
using smolqlite::fuzz::Hazards;
using smolqlite::fuzz::Journal;
using smolqlite::fuzz::Memfs;
using smolqlite::fuzz::OpenRead;
using smolqlite::fuzz::Outcome;
using smolqlite::fuzz::Row;
using smolqlite::fuzz::Schema;
using smolqlite::fuzz::Twin;
using smolqlite::fuzz::Violation;

namespace {

constexpr std::size_t kConnections = 3;
constexpr int kMaxFill = 32;
constexpr int kMaxSteps = 128;
constexpr std::size_t kMaxAdvance = 8;

/// One connection, the rows it saw when its read transaction began, if one is
/// open, and the read it left half done, if any.
struct Session {
  std::unique_ptr<Connection> Db;
  std::optional<std::vector<Row>> Seen;
  std::optional<OpenRead> Reading;

  void Close(Twin& twin) {
    if (Reading) {
      while (twin.Advance(*Reading, kMaxAdvance)) {}

      Reading.reset();
    }

    if (Seen) {
      Seen.reset();
      twin.Settle(*Db);
    }
  }
};

void StepInSnapshot(FuzzedDataProvider& fdp, Twin& twin, Session& session) {
  switch (fdp.ConsumeIntegralInRange(0, 3)) {
    case 0:
      session.Close(twin);
      return;
    case 1:
      if (!twin.Read(*session.Db)) {
        smolqlite::fuzz::Violation("a read in a read transaction succeeds", "");
      }
      return;
    default: {
      const auto now = twin.Snapshot(*session.Db);
      if (now != session.Seen) {
        smolqlite::fuzz::Violation(
            "a read transaction keeps seeing the rows it began with", "");
      }
      return;
    }
  }
}

void StepWhileReading(FuzzedDataProvider& fdp, Twin& twin, Session& session) {
  if (!session.Reading) {
    return;
  }

  const Connection& db = *session.Db;
  OpenRead& read = session.Reading.value();
  enum class Kind : std::uint8_t { kAdvance, kRead, kService, kWrite };
  constexpr std::array kKinds = {
      Kind::kAdvance, Kind::kAdvance, Kind::kAdvance,
      Kind::kRead,    Kind::kService, Kind::kWrite,
  };
  const Kind picked =
      kKinds.at(fdp.ConsumeIntegralInRange<std::size_t>(0, kKinds.size() - 1));
  // The twin checks smolqlite's tables after a write or a pack, which a
  // snapshot from before the merge does not hold.
  const Kind kind =
      read.Merged || picked == Kind::kAdvance ? picked : Kind::kRead;
  bool finished = true;
  switch (kind) {
    case Kind::kAdvance:
      if (!twin.Advance(read, fdp.ConsumeIntegralInRange(1UZ, kMaxAdvance))) {
        session.Reading.reset();
      }
      return;
    case Kind::kRead:
      finished = twin.Read(db);
      break;
    case Kind::kService:
      read.Held = std::max(read.Held, OpenRead::Promise::kValues);
      finished = twin.Service(db);
      break;
    case Kind::kWrite:
      read.Held = OpenRead::Promise::kNothing;
      finished = twin.Write(db);
      break;
  }

  if (!finished) {
    session.Reading.reset();
    twin.Settle(db);
  }
}

void StepOutsideSnapshot(FuzzedDataProvider& fdp, Twin& twin,
                         Session& session) {
  const Connection& db = *session.Db;
  enum class Kind : std::uint8_t {
    kBegin,
    kService,
    kConvert,
    kRead,
    kHold,
    kWrite,
  };
  constexpr std::array kKinds = {
      Kind::kBegin, Kind::kBegin, Kind::kService, Kind::kConvert,
      Kind::kRead,  Kind::kHold,  Kind::kHold,    Kind::kWrite,
      Kind::kWrite, Kind::kWrite, Kind::kWrite,   Kind::kWrite,
  };
  bool finished = true;
  switch (kKinds.at(
      fdp.ConsumeIntegralInRange<std::size_t>(0, kKinds.size() - 1))) {
    case Kind::kBegin:
      if (db.Run("BEGIN").Ok()) {
        session.Seen = twin.Snapshot(db);
        finished = session.Seen.has_value();
      }
      break;
    case Kind::kService:
      finished = twin.Service(db);
      break;
    case Kind::kConvert:
      finished = twin.IsConverted() ||
                 twin.Convert(db) != smolqlite::fuzz::Conversion::kInterrupted;
      break;
    case Kind::kRead:
      finished = twin.Read(db);
      break;
    case Kind::kHold:
      session.Reading = twin.BeginRead(db);
      break;
    case Kind::kWrite:
      finished = twin.Write(db);
      break;
  }

  if (!finished) {
    session.Seen.reset();
    twin.Settle(db);
  }
}

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  smolqlite::fuzz::RegisterExtension();
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  const Memfs memfs{fdp.ConsumeIntegral<std::uint64_t>()};
  Twin twin{fdp,
            Schema::Generate(fdp, Hazards::kNone, Journal::kDurable),
            {
                .AtomicPairs = true,
                .TrackCommits = false,
                .Tolerated = [](const Outcome& outcome) -> bool {
                  return outcome.PrimaryCode() == SQLITE_BUSY ||
                         outcome.PrimaryCode() == SQLITE_LOCKED;
                },
            }};
  std::array<Session, kConnections> sessions;
  for (Session& session : sessions) {
    session.Db = twin.Connect();
  }

  if (!twin.Create(*sessions.front().Db) ||
      !twin.Fill(*sessions.front().Db,
                 fdp.ConsumeIntegralInRange(0, kMaxFill))) {
    Violation("a table fills while no other connection holds a lock", "");
  }

  for (int step = 0; step < kMaxSteps && fdp.remaining_bytes() > 0; ++step) {
    Session& session = sessions.at(
        fdp.ConsumeIntegralInRange<std::size_t>(0, kConnections - 1));
    if (session.Seen) {
      StepInSnapshot(fdp, twin, session);
    } else if (session.Reading) {
      StepWhileReading(fdp, twin, session);
    } else {
      StepOutsideSnapshot(fdp, twin, session);
    }
  }

  for (Session& session : sessions) {
    session.Close(twin);
  }

  const Connection& db = *sessions.front().Db;
  if ((!twin.IsConverted() && twin.Convert(db) != Conversion::kAccepted) ||
      !twin.Service(db) || !twin.Check(db)) {
    Violation("the final service runs once every reader finishes", "");
  }

  return 0;
}
