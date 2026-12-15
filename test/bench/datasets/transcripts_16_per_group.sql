ATTACH 'agent_transcripts.db' AS dataset;

CREATE TABLE entries (grp INTEGER NOT NULL, ord INTEGER NOT NULL, body TEXT);
INSERT INTO entries
SELECT (grp - 1) / 16, row_number() OVER (ORDER BY grp, ord), body
  FROM dataset.entries;
