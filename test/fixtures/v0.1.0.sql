PRAGMA page_size = 512;

CREATE TABLE plain(
  grp NOT NULL,
  ord INTEGER NOT NULL,
  body,
  UNIQUE (grp, ord)
);

CREATE TABLE small(
  grp NOT NULL,
  ord INTEGER NOT NULL,
  body,
  UNIQUE (grp, ord)
);

CREATE TABLE trained(
  grp NOT NULL,
  ord INTEGER NOT NULL,
  body,
  UNIQUE (grp, ord)
);

SELECT smolqlite_column(column1, 'body', '{
  "group": "grp",
  "order": "ord",
  "counter": "rowid",
  "tiers": [
    {"idle_time_ms": 0, "chunk_size_bytes": 4096, "level": 1},
    {"idle_time_ms": 86400000, "chunk_size_bytes": 16384, "level": 9}
  ],
  "cache_size_bytes": 1048576
}')
  FROM (VALUES ('small'), ('trained'));

CREATE TEMP TRIGGER copy_insert AFTER INSERT ON main.plain
BEGIN
  INSERT INTO small(grp, ord, body_inline) VALUES (NEW.grp, NEW.ord, NEW.body);
  INSERT INTO trained(grp, ord, body_inline) VALUES (NEW.grp, NEW.ord, NEW.body);
END;

CREATE TEMP TRIGGER copy_update AFTER UPDATE ON main.plain
BEGIN
  UPDATE small SET body_inline = NEW.body WHERE grp = NEW.grp AND ord = NEW.ord;
  UPDATE trained SET body_inline = NEW.body WHERE grp = NEW.grp AND ord = NEW.ord;
END;

CREATE TEMP TRIGGER copy_delete AFTER DELETE ON main.plain
BEGIN
  DELETE FROM small WHERE grp = OLD.grp AND ord = OLD.ord;
  DELETE FROM trained WHERE grp = OLD.grp AND ord = OLD.ord;
END;

CREATE TEMP TABLE groups AS
  SELECT column1 AS grp FROM (VALUES ('text'), (7), (0.5), (x'00ff'));

INSERT INTO plain(grp, ord, body)
SELECT grp, value * 3 - 20,
       CASE value % 8
         WHEN 0 THEN NULL
         WHEN 1 THEN value
         WHEN 2 THEN value / 4.0
         WHEN 3 THEN ''
         WHEN 4 THEN CAST(format('blob %d', value) AS BLOB)
         ELSE format('row %d of %s: %s', value, quote(grp), replace(hex(zeroblob(80)), '0', 'body '))
       END
  FROM groups, generate_series(0, 31);

INSERT INTO trained(grp, ord, body_inline)
SELECT 'training', value,
       (SELECT group_concat(random() & 1, '') FROM generate_series(1, 65536 + training.value))
  FROM generate_series(1, 160) AS training;

SELECT smolqlite_service(60000);

DELETE FROM trained WHERE grp = 'training';

UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - 86400000;
UPDATE _smolqlite_1_chunks SET idle_since_ms = idle_since_ms - 86400000;
UPDATE _smolqlite_2_checkpoints SET time_ms = time_ms - 86400000;
UPDATE _smolqlite_2_chunks SET idle_since_ms = idle_since_ms - 86400000;

SELECT smolqlite_service(60000);

INSERT INTO plain(grp, ord, body)
SELECT grp, value, format('later row %d of %s', value, quote(grp))
  FROM groups, generate_series(100, 115);

SELECT smolqlite_service(60000);

DELETE FROM plain WHERE ord IN (-5, 101);
UPDATE plain SET body = 'updated' WHERE ord IN (-2, 102);
INSERT INTO plain(grp, ord, body) SELECT grp, 200, 'inline' FROM groups;

UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - 86400000;
UPDATE _smolqlite_1_chunks SET idle_since_ms = idle_since_ms - 86400000;
UPDATE _smolqlite_2_checkpoints SET time_ms = time_ms - 86400000;
UPDATE _smolqlite_2_chunks SET idle_since_ms = idle_since_ms - 86400000;

VACUUM;
