ATTACH 'chat.db' AS dataset;

CREATE TABLE entries (grp INTEGER NOT NULL, ord INTEGER NOT NULL, body TEXT);
INSERT INTO entries
SELECT trees.id, entries.ord, entries.body
  FROM (SELECT grp, row_number() OVER (ORDER BY grp) AS id
          FROM (SELECT DISTINCT grp FROM dataset.entries ORDER BY grp LIMIT 700)) AS trees
  JOIN dataset.entries AS entries USING (grp)
 ORDER BY trees.id, entries.ord;
