ALTER TABLE library ADD COLUMN generation INTEGER NOT NULL DEFAULT 0;
ALTER TABLE section ADD COLUMN position INTEGER;
ALTER TABLE section ADD COLUMN revision INTEGER NOT NULL DEFAULT 1;
ALTER TABLE work ADD COLUMN position INTEGER;
ALTER TABLE work ADD COLUMN series TEXT NOT NULL DEFAULT '';
ALTER TABLE work ADD COLUMN sequence TEXT NOT NULL DEFAULT '';
ALTER TABLE work ADD COLUMN tags TEXT NOT NULL DEFAULT '[]' CHECK(json_type(tags)='array');
ALTER TABLE work ADD COLUMN notes TEXT NOT NULL DEFAULT '';
ALTER TABLE work ADD COLUMN curation_note TEXT NOT NULL DEFAULT '';
ALTER TABLE work ADD COLUMN release_watch TEXT CHECK(release_watch IN ('yes','maybe','no'));
ALTER TABLE work ADD COLUMN preferred_file TEXT REFERENCES book_file;
ALTER TABLE work ADD COLUMN cover_path TEXT;

CREATE TABLE file_origin (
    file_id TEXT PRIMARY KEY REFERENCES book_file,
    original_path TEXT NOT NULL UNIQUE,
    metadata TEXT NOT NULL CHECK(json_type(metadata)='object')
) STRICT;

CREATE TABLE attachment (
    id TEXT PRIMARY KEY,
    original_path TEXT NOT NULL UNIQUE,
    path TEXT NOT NULL UNIQUE,
    size INTEGER NOT NULL CHECK(size>=0),
    sha256 BLOB NOT NULL CHECK(length(sha256)=32)
) STRICT;

CREATE TABLE shelf_note (
    id TEXT PRIMARY KEY,
    original_path TEXT NOT NULL UNIQUE,
    title TEXT NOT NULL,
    kind TEXT NOT NULL,
    release_watch TEXT NOT NULL CHECK(release_watch IN ('yes','maybe','no')),
    metadata TEXT NOT NULL CHECK(json_type(metadata)='object'),
    body TEXT NOT NULL,
    revision INTEGER NOT NULL DEFAULT 1
) STRICT;

CREATE TABLE release_detail (
    release_id TEXT PRIMARY KEY REFERENCES pending_release ON DELETE CASCADE,
    metadata TEXT NOT NULL CHECK(json_type(metadata)='object')
) STRICT;

CREATE TABLE curation_receipt (
    request_id TEXT PRIMARY KEY,
    intent BLOB NOT NULL CHECK(length(intent)=32),
    result TEXT NOT NULL CHECK(json_type(result)='object')
) STRICT;

CREATE TABLE acquisition (
    release_id TEXT PRIMARY KEY,
    file_id TEXT NOT NULL REFERENCES book_file,
    title TEXT NOT NULL,
    metadata TEXT NOT NULL CHECK(json_type(metadata)='object')
) STRICT;

CREATE INDEX work_section ON work(section_id,position);
CREATE INDEX edition_work ON edition(work_id);
CREATE INDEX file_edition ON book_file(edition_id);
PRAGMA user_version=2;
