CREATE TABLE entries (grp INTEGER NOT NULL, ord INTEGER NOT NULL, body BLOB);
INSERT INTO entries SELECT value, 1, sha3(value, 512) FROM generate_series(1, 100000);
