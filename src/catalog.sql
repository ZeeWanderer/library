PRAGMA application_id = 0x4c494252;
PRAGMA user_version = 1;

CREATE TABLE library (
    singleton INTEGER PRIMARY KEY CHECK (singleton = 1),
    id TEXT NOT NULL UNIQUE
) STRICT;

CREATE TABLE section (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    name_key TEXT NOT NULL UNIQUE
) STRICT;

CREATE TABLE work (
    id TEXT PRIMARY KEY,
    section_id TEXT NOT NULL REFERENCES section,
    title TEXT NOT NULL,
    author TEXT NOT NULL DEFAULT '',
    revision INTEGER NOT NULL DEFAULT 1
) STRICT;

CREATE TABLE edition (
    id TEXT PRIMARY KEY,
    work_id TEXT NOT NULL REFERENCES work
) STRICT;

CREATE TABLE book_file (
    id TEXT PRIMARY KEY,
    edition_id TEXT NOT NULL REFERENCES edition,
    path TEXT NOT NULL UNIQUE,
    original_name TEXT NOT NULL,
    sha256 BLOB NOT NULL CHECK (length(sha256) = 32),
    size INTEGER NOT NULL CHECK (size > 0)
) STRICT;

CREATE TABLE progress (
    file_id TEXT NOT NULL REFERENCES book_file,
    source TEXT NOT NULL,
    locator TEXT NOT NULL,
    observed_at TEXT NOT NULL,
    PRIMARY KEY (file_id, source)
) STRICT;

CREATE TABLE pending_release (
    id TEXT PRIMARY KEY,
    title TEXT NOT NULL,
    revision INTEGER NOT NULL DEFAULT 1
) STRICT;

CREATE TABLE import_receipt (
    source_key BLOB PRIMARY KEY,
    source_sha256 BLOB NOT NULL,
    intent BLOB NOT NULL,
    file_id TEXT NOT NULL UNIQUE REFERENCES book_file
) STRICT;
