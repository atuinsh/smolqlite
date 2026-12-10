/// One group has three rows, so it can have chunks to rewrite and others to
/// leave alone. The second reuses an order, so a bug that ignores groups shows.
module smolqlite_test {
  import smolqlite(
    KEYS = Set(("a", 1), ("a", 2), ("a", 3), ("b", 1)),
    CONTENTS = Set("x", "y")
  ).* from "./smolqlite"

  run replacedContentNeverComesBackTest =
    init
      .then(insert(("a", 1), Content("x")))
      .then(pack(Map(("a", 1) -> "x")))
      .then(evict(("a", 1)))
      .then(insert(("a", 1), Content("y")))
      .then(pack(Map(("a", 1) -> "y")))
      .expect(db.read(("a", 1)) == Set(Content("y")))
      .expect(db.chunks == Set(Map(("a", 1) -> "y")))

  run rewriteReclaimsHintedAndUnhintedCopiesTest =
    init
      .then(insert(("a", 1), Content("x")))
      .then(insert(("a", 2), Content("x")))
      .then(insert(("a", 3), Content("y")))
      .then(pack(Map(("a", 1) -> "x", ("a", 3) -> "y")))
      .then(pack(Map(("a", 2) -> "x")))
      .then(delete(("a", 1)))
      .then(evict(("a", 2)))
      .expect(db.dead == Set(("a", 1)))
      .then(rewrite(db.chunks))
      .expect(db.chunks == Set(Map(("a", 3) -> "y")))
      .expect(db.dead == Set())

  run packedRowCannotBeRekeyedTest =
    init
      .then(insert(("a", 1), Content("x")))
      .then(pack(Map(("a", 1) -> "x")))
      .then(rekey(("a", 1), ("a", 2)).fail())

  /// `UPDATE m SET body_inline = body` first, then the rekey.
  run unpackedRowCanBeRekeyedTest =
    init
      .then(insert(("a", 1), Content("x")))
      .then(pack(Map(("a", 1) -> "x")))
      .then(update(("a", 1), Content("x")))
      .then(rekey(("a", 1), ("a", 2)))
      .expect(db.read(("a", 2)) == Set(Content("x")))
      .expect(db.dead == Set(("a", 1)))
}
