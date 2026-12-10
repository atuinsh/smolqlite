-- JSON escapes control characters, so no line holds the column separator.
.mode ascii
.separator "\x1f" "\n"
CREATE TEMP TABLE lines (line TEXT);
.import --schema temp "|gunzip -c oasst2.jsonl.gz" lines

CREATE TABLE entries (grp TEXT NOT NULL, ord INTEGER NOT NULL, body TEXT);
INSERT INTO entries
SELECT line ->> 'message_tree_id',
       row_number() OVER (PARTITION BY line ->> 'message_tree_id'
                          ORDER BY line ->> 'created_date', line ->> 'message_id'),
       line ->> 'text'
  FROM lines;
