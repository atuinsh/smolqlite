ATTACH 'agent_transcripts.db' AS dataset;

CREATE TABLE entries (grp INTEGER NOT NULL, ord INTEGER NOT NULL, body TEXT);
INSERT INTO entries
SELECT grp, ord, body FROM dataset.entries WHERE grp <= 10 ORDER BY grp, ord;
