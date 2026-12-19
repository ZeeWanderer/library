ALTER TABLE progress ADD COLUMN fallback TEXT;
ALTER TABLE progress ADD COLUMN spine_path TEXT;
ALTER TABLE progress ADD COLUMN section_sha256 BLOB CHECK(section_sha256 IS NULL OR length(section_sha256)=32);
ALTER TABLE progress ADD COLUMN quote_before TEXT;
ALTER TABLE progress ADD COLUMN quote_after TEXT;
PRAGMA user_version=3;
