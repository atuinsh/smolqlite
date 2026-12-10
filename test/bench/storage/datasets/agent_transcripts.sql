-- JSON escapes control characters, so no line holds the column separator.
.mode ascii
.separator "\x1f" "\n"
CREATE TEMP TABLE lines (line TEXT);
.import --schema temp deepswe.jsonl lines

CREATE TABLE entries (grp INTEGER NOT NULL, ord INTEGER NOT NULL, body TEXT);
INSERT INTO entries
SELECT lines.rowid, message.key, message.value ->> 'content'
  FROM lines, json_each(line, '$.messages') AS message;
