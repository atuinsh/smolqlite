ATTACH 'random_blobs.db' AS dataset;

CREATE TABLE entries (grp INTEGER NOT NULL, ord INTEGER NOT NULL, body BLOB);
INSERT INTO entries
SELECT grp, ord, body FROM dataset.entries WHERE grp <= 10000 ORDER BY grp, ord;
