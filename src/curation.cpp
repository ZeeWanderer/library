module;

#include <QCryptographicHash>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSqlQuery>
#include <QRegularExpression>
#include <QSqlRecord>
#include <QUrl>
#include <QUuid>
#include <QVariant>
#include <algorithm>
#include <stdexcept>

module library.catalog;
import library.booksources;
import library.coverimage;
import library.epub;

namespace {
using Object = QJsonObject;
using Array = QJsonArray;
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }

QByteArray json(const Object &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
QByteArray digest(const Object &value)
{
    return QCryptographicHash::hash(json(value), QCryptographicHash::Sha256);
}
Object object(const Object &fields, const Array &required = {})
{
    return {{"type","object"},{"properties",fields},{"required",required},{"additionalProperties",false}};
}
Object string(int max = 256, int min = 1)
{
    return {{"type","string"},{"maxLength",max},{"minLength",min}};
}
Object number(int maximum = 2147483647, int minimum = 0)
{
    return {{"type","integer"},{"minimum",minimum},{"maximum",maximum}};
}
Object boolean() { return {{"type","boolean"}}; }
Object combined(Object left, const Object &right)
{
    for (auto it = right.begin(); it != right.end(); ++it)
        left.insert(it.key(),it.value());
    return left;
}

// The published schemas and runtime validator use the same small vocabulary.
// Reject unexpected keys, including nested ones, even when the client did no validation.
void validate(QJsonValue value, Object schema, QString path = "arguments")
{
    const auto type = schema["type"].toString();
    const auto error = "Invalid " + path;
    if (type == "object") {
        const auto fields = schema["properties"].toObject();
        const auto input = value.toObject();
        if (!value.isObject() || (path == "arguments.patch" && input.isEmpty()))
            fail(error);
        for (const auto &name : schema["required"].toArray())
            if (!input.contains(name.toString()))
                fail("Missing " + path + "." + name.toString());
        for (auto i = input.begin(); i != input.end(); ++i) {
            if (!fields.contains(i.key()))
                fail("Unknown field " + path + "." + i.key());
            validate(i.value(), fields[i.key()].toObject(), path + "." + i.key());
        }
    } else if (type == "array") {
        if (!value.isArray() || value.toArray().size() < schema["minItems"].toInt()
            || value.toArray().size() > schema["maxItems"].toInt())
            fail(error);
        for (const auto &item : value.toArray())
            validate(item, schema["items"].toObject(), path + "[]");
    } else if (type == "string") {
        const auto text = value.toString();
        if (!value.isString() || text.contains(QChar::Null)
            || text.trimmed().size() < schema["minLength"].toInt()
            || (schema.contains("maxLength") && text.size() > schema["maxLength"].toInt())
            || (schema.contains("enum") && !schema["enum"].toArray().contains(value)))
            fail(error);
    } else if (type == "integer") {
        const auto n = value.toInteger(-1);
        if (n < schema["minimum"].toInteger() || n > schema["maximum"].toInteger())
            fail(error);
    } else if (type != "boolean" || !value.isBool()) {
        fail(error);
    }
}

Object row(const QSqlQuery &q)
{
    Object out;
    const auto rec = q.record();
    for (int i = 0; i < rec.count(); ++i) {
        const auto name = rec.fieldName(i);
        if (name == "metadata" || name == "tags") {
            const auto doc = QJsonDocument::fromJson(q.value(i).toByteArray());
            out[name] = doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object());
        } else {
            out[name] = q.isNull(i) ? QJsonValue::Null : QJsonValue::fromVariant(q.value(i));
        }
    }
    return out;
}

Object one(QSqlQuery q)
{
    if (!q.next())
        fail("Record not found. Refresh the library.");
    return row(q);
}

const auto bookFields = QStringLiteral(
    "SELECT w.id work_id,w.revision,w.title,w.author,w.series,w.sequence,w.tags,"
    "w.position,w.section_id,s.name collection,w.release_watch,w.preferred_file ");
const auto releaseFields = QStringLiteral(
    "SELECT p.id release_id,p.title,p.revision,d.metadata FROM pending_release p "
    "LEFT JOIN release_detail d ON d.release_id=p.id ");

Object pageResult(const Array &items, int total, int offset, int limit)
{
    return {{"items",items},{"total",total},{"next_offset",total-offset > limit
            ? QJsonValue(offset+limit) : QJsonValue(QJsonValue::Null)}};
}

bool validDate(QString date)
{
    if (date.size() == 4)
        date += "-01";
    if (date.size() == 7)
        date += "-01";
    return date.size() == 10 && QDate::fromString(date,Qt::ISODate).isValid();
}
}

Curation::Curation(const QString &directory, bool readOnly)
    : root(QFileInfo(directory).canonicalFilePath()), readOnly(readOnly)
{
    if (directory.isEmpty() || root.isEmpty())
        fail("Choose an existing managed library.");
    libraryId = Catalog(root,Catalog::Access::ReadOnly).id();
}

static Array toolSchemas(bool readOnly)
{
    Array list;
    const auto add = [&](QString name, QString description, Object fields,
                         Array required = {}, bool edits = false) {
        if (edits)
            description += " Preview edits, then repeat with preview_token and a fresh request_id. Retry unchanged.";
        const bool online = name == "search_book_sources" || name == "preview_cover";
        list.append(Object{{"name",name},{"description",description},{"inputSchema",object(fields,required)},
                           {"annotations",Object{{"readOnlyHint",!edits},{"openWorldHint",online},
                                                {"destructiveHint",edits},{"idempotentHint",true}}}});
    };
    const auto id = string(96);
    const auto watch = combined(string(), {{"enum",Array{"yes","maybe","no"}}});
    const Object page{{"query",string(512,0)},{"offset",number()},{"limit",number(100,1)}};
    const Object change{{"library_id",id},{"expected_revision",number()},
                        {"preview_token",string(64,64)},{"request_id",string(128)}};
    const Array fields{"author","collection","series","sequence","tags","needs_review","position",
                       "section_id","release_watch","preferred_file"};
    add("search_library","Search titles, authors, collections, series, tags and paths. Returns 25 summaries by default. "
        "Set fields for columns beyond work_id, revision and title. Use [] for just those three. "
        "Order recent ranks by latest import receipt, including added formats.",
        combined(page,{{"section_id",id},{"tag",string()},{"needs_review",boolean()},
                       {"order",Object{{"type","string"},{"enum",Array{"shelf","recent"}}}},
                       {"fields",Object{{"type","array"},{"maxItems",fields.size()},
                                        {"items",Object{{"type","string"},{"enum",fields}}}}}}));
    add("inspect_book","Inspect work_id or up to 10 work_ids in order. include_quality checks file digests, import order, EPUB ISBN and image sizes. "
        "Notes, progress and imported metadata are opt-in.",
        {{"work_id",id},{"work_ids",Object{{"type","array"},{"minItems",1},{"maxItems",10},{"items",id}}},
         {"include_notes",boolean()},{"include_progress",boolean()},{"include_origin",boolean()},{"include_quality",boolean()}});
    add("search_book_sources","Send only query to one public catalog. Use openlibrary for ISBN, title and author or exact OL…M ID. "
        "Pass OL…W to covers for distinct jackets from 50 editions per page or editions for all records. "
        "Follow next_offset even on empty pages. Crossref has metadata only.",
        {{"provider",Object{{"type","string"},{"enum",Array{"openlibrary","editions","covers","crossref"}}}},
         {"query",string()},{"offset",number(9990)}},{"provider","query"});
    add("preview_cover","Show current art by work_id, an embedded EPUB cover by work_id and file_id, or download an Open Library "
        "cover_id. For a local JPEG/PNG place a copy at cache/cover-candidates/<sha256> and pass candidate_sha256. "
        "Optional max_edge or jpeg_quality stages a JPEG (defaults 8192, 85). Only the last preview is staged. "
        "Use its sha256 in update_metadata.patch.cover.",
        {{"cover_id",number(2147483647,1)},{"work_id",id},{"file_id",id},{"candidate_sha256",string(64,64)},
         {"max_edge",number(8192,256)},{"jpeg_quality",number(100,30)}});
    add("list_release_watches","List pending releases (default), shelves or books with explicit watches. Filter by watch for shelves/books. Request a shelf_id for its notes. Today counts as upcoming.",
        combined(page,{{"scope",combined(string(),{{"enum",Array{"pending","shelves","books"}}})},
                       {"watch",watch},{"shelf_id",id}}));
    if (readOnly) {
        add("manage_collections","List ordered top-level collections including empty ones.",page);
        return list;
    }
    add("manage_collections","List ordered collections with no patch. Books is the fixed first collection for all formats. Patch a custom collection's name or position by section_id with library_id and expected_revision. Omit section_id to create using generation as expected_revision.",
        combined(page,combined(change,{{"section_id",id},{"patch",object({{"name",string()},{"position",number()}})}})),{},true);
    const Object tags{{"type","array"},{"items",string(120)},{"maxItems",64}};
    const auto bibliography = object({{"edition_id",id},{"isbn",string(32,0)},{"publisher",string(256,0)},
        {"published",string(64,0)},{"language",string(48,0)},{"openlibrary_work",string(18,0)},
        {"openlibrary_edition",string(18,0)}},{"edition_id"});
    add("update_metadata","Patch one work. Use bibliography with edition_id for verified publication details. "
        "Set cover to a staged preview_cover SHA-256. Check file_changes for EPUB replacement or shelf-only art. "
        "Use section_id for placement, position for order, sequence for labels like 10.5. Empty optional text or tags clears that field.",
        combined(change,{{"work_id",id},{"patch",object({
            {"title",string(1024)},{"author",string(1024,0)},{"series",string(512,0)},{"sequence",string(64,0)},
            {"notes",string(16384,0)},{"curation_note",string(16384,0)},{"tags",tags},{"position",number()},
            {"release_watch",watch},{"section_id",id},{"preferred_file",id},{"cover",string(64,64)},{"bibliography",bibliography}})}}),
        {"library_id","work_id","expected_revision","patch"},true);
    add("update_releases","Patch a pending release by release_id or create using generation as expected_revision. Supply title, kind, release_date (YYYY, YYYY-MM or YYYY-MM-DD), source_url and last_checked (YYYY-MM-DD) for new entries. For shelf_id patch only release_watch.",
        combined(change,{{"release_id",id},{"shelf_id",id},{"patch",object({
            {"title",string(1024)},{"author",string(512,0)},{"kind",string()},{"bookshelf",string()},
            {"shelf",string()},{"sequence",string(64,0)},{"release_date",string(10)},{"last_checked",string(10)},
            {"source_url",string(2048)},{"note",string(4096,0)},{"local_status",string(64)},
            {"language",string(64)},{"territory",string(64)},{"edition",string()},{"release_watch",watch}})}}),
        {"library_id","expected_revision","patch"},true);
    add("reconcile_holdings","Close one confirmed pending release against an existing file. Verify the preview's edition and kind. Never infer a match just from the title.",
        combined(change,{{"release_id",id},{"work_id",id},{"work_revision",number()},{"file_id",id},{"edition_id",id},{"kind",string()}}),
        {"library_id","expected_revision","release_id","work_id","work_revision","file_id","edition_id","kind"},true);
    return list;
}

QJsonArray Curation::tools() const
{
    static const Array readers = toolSchemas(true);
    static const Array editors = toolSchemas(false);
    return readOnly ? readers : editors;
}

// The metadata and import digests belong to the catalog snapshot. Inspect the
// actual bytes only after releasing it so a large batch cannot block COMMIT.
static Object fileQuality(const QString &path, const QString &importHash)
{
    Object quality;
    QFile input(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (input.open(QIODevice::ReadOnly) && hash.addData(&input)) {
        quality["current_bytes"] = input.size();
        quality["current_sha256"] = QString::fromLatin1(hash.result().toHex());
        quality["matches_import"] = quality["current_sha256"] == importHash;
    } else quality["error"] = "Could not read the file.";
    if (path.endsWith(".epub")) {
        try {
            quality["epub"] = epubInventory(path);
        } catch (const std::exception &error) {
            quality["epub_error"] = QString::fromUtf8(error.what());
        }
    }
    return quality;
}

static void inspectFiles(Catalog &db, Object &work)
{
    auto files = work["files"].toArray();
    for (auto row : files) {
        auto file = row.toObject();
        const auto path = db.filePath(file["file_id"].toString());
        file["available"] = !path.isEmpty();
        if (!path.isEmpty())
            file["quality"] = fileQuality(path,file["import_sha256"].toString());
        row = file;
    }
    work["files"] = files;
}

QJsonObject Curation::call(const QString &tool, const Object &args)
{
    Object schema;
    for (const QJsonValue entry : tools())
        if (entry["name"] == tool)
            schema = entry["inputSchema"].toObject();
    if (schema.isEmpty())
        fail("Unknown or disabled tool.");
    validate(args,schema);
    if (tool == "search_book_sources")
        return BookSources::search(args["provider"].toString(),args["query"].toString(),args["offset"].toInt());
    if (tool == "preview_cover") {
        const int sources = args.contains("work_id") + args.contains("cover_id") + args.contains("candidate_sha256");
        if (sources != 1 || (args.contains("file_id") && !args.contains("work_id")))
            fail("Choose work_id with optional file_id, cover_id, or candidate_sha256.");
        CoverImage image;
        if (args.contains("cover_id")) {
            image = BookSources::cover(args["cover_id"].toInt());
        } else if (args.contains("candidate_sha256")) {
            Catalog db(root,Catalog::Access::ReadOnly,libraryId);
            const auto key = args["candidate_sha256"].toString();
            if (QString::fromLatin1(QByteArray::fromHex(key.toLatin1()).toHex()) != key)
                fail("Supply the lowercase SHA-256 of the candidate cover.");
            const auto path = db.root.absoluteFilePath("cache/cover-candidates/" + key);
            if (QFileInfo(path).canonicalFilePath() != path)
                fail("Place a regular file at cache/cover-candidates/<sha256> in this library.");
            image = CoverImage::fromFile(path);
            if (image.key() != key) fail("The candidate cover no longer matches its digest.");
        } else {
            Catalog db(root,Catalog::Access::ReadOnly,libraryId);
            const QString work = args["work_id"].toString();
            const auto selected = db.coverDetails(work)["file_id"].toString();
            auto files = db.query("SELECT f.id,w.cover_path,w.revision FROM work w JOIN edition e ON e.work_id=w.id "
                                  "JOIN book_file f ON f.edition_id=e.id WHERE w.id=? "
                                  "ORDER BY (f.id=?) DESC,(f.id=w.preferred_file) DESC,f.id",{work,selected});
            while (files.next()) {
                const auto id = files.value(0).toString();
                if (args.contains("file_id") && args["file_id"] != id) continue;
                const auto relative = files.value(1).toString();
                files.finish(); // Release the SQLite cursor before decoding the cover.
                if (!args.contains("file_id") && !relative.isEmpty()) {
                    const auto path = db.root.absoluteFilePath(relative);
                    if (!relative.startsWith("attachments/covers/") || QDir::cleanPath(relative) != relative ||
                        QFileInfo(path).canonicalFilePath() != path)
                        fail("Managed cover unavailable. Specify an EPUB file_id for embedded artwork.");
                    image = CoverImage::fromFile(path);
                } else {
                    const auto path = db.filePath(id);
                    if (!path.endsWith(".epub")) fail("No managed cover or readable EPUB for this file.");
                    image = CoverImage::decode(readEpub(path,true).cover,"epub:" + id);
                }
                break;
            }
            if (image.key().isEmpty()) fail("No matching work and file. Refresh with inspect_book.");
        }
        const auto original = image.details();
        const bool resize = args.contains("max_edge") || args.contains("jpeg_quality");
        if (resize)
            image = image.optimized(args["max_edge"].toInt(8192),args["jpeg_quality"].toInt(85));
        stage(image);
        auto result = image.details();
        if (resize) result["original"] = original;
        return result;
    }
    const bool edit = args.contains("patch") || tool == "reconcile_holdings";
    const bool apply = args.contains("preview_token");
    if (apply != args.contains("request_id") || (apply && (!edit || readOnly)))
        fail("Applying requires a patch or match, preview_token and request_id.");
    if (edit && (args["library_id"] != libraryId || !args.contains("expected_revision")))
        fail("Supply this library_id and the expected_revision.");
    if (tool == "manage_collections") {
        const QStringList permitted = edit
            ? QStringList{"patch","library_id","expected_revision","preview_token","request_id","section_id"}
            : QStringList{"query","offset","limit"};
        for (const auto &key : args.keys())
            if (!permitted.contains(key))
                fail("Separate collection listing from edits.");
    }

    QLockFile lock(QDir(root).filePath(".publish.lock"));
    if (apply && !lock.tryLock(3000))
        fail("Library busy. Retry later.");
    Catalog db(root,apply ? Catalog::Access::Curation : Catalog::Access::ReadOnly);
    if (db.id() != libraryId || db.root.absolutePath() != root)
        fail("The library changed. Restart the connection.");
    if (apply) {
        db.checkIdentity();
        db.recoverPublication();
    }
    Catalog::CoverEdit artwork;
    Object result;
    db.query(apply ? "BEGIN IMMEDIATE" : "BEGIN");
    try {
        result = edit ? change(db,tool,args,artwork) : read(db,tool,args);
        result["library_id"] = libraryId;
        if (!result.contains("generation"))
            result["generation"] = db.generation();
        db.query("COMMIT");
    } catch (...) {
        db.connection.db.rollback();
        if (apply) db.recoverPublication();
        throw;
    }
    if (apply && !artwork.retire.isEmpty()) {
        db.recoverPublication();
        db.releaseCovers(artwork.retire);
    }
    if (tool == "inspect_book" && args["include_quality"].toBool()) {
        if (args.contains("work_id")) {
            inspectFiles(db,result);
        } else {
            auto items = result["items"].toArray();
            for (auto row : items) {
                auto work = row.toObject();
                inspectFiles(db,work);
                row = work;
            }
            result["items"] = items;
        }
    }
    return result;
}

QJsonObject Curation::search(Catalog &db, const Object &args) const
{
    const auto text = args["query"].toString().trimmed();
    const int offset = args["offset"].toInt(), limit = args["limit"].toInt(25);
    QStringList predicates;
    QVariantList bindings;
    if (args.contains("section_id")) {
        predicates << "w.section_id=?";
        bindings << args["section_id"].toString();
    }
    if (args.contains("needs_review"))
        predicates << (args["needs_review"].toBool() ? "w.curation_note!=''" : "w.curation_note=''");
    if (args.contains("tag")) {
        predicates << "EXISTS (SELECT 1 FROM json_each(w.tags) WHERE value=?)";
        bindings << args["tag"].toString();
    }
    const QString where = predicates.isEmpty() ? QString() : " WHERE " + predicates.join(" AND ");
    QString sql = bookFields + ",(w.curation_note!='') needs_review ";
    if (!text.isEmpty())
        sql += ",(SELECT group_concat(coalesce(o.original_path,f.original_name),char(10)) FROM book_file f "
               "JOIN edition e ON f.edition_id=e.id LEFT JOIN file_origin o ON o.file_id=f.id WHERE e.work_id=w.id) paths ";
    sql += "FROM work w JOIN section s ON s.id=w.section_id" + where + " ORDER BY ";
    if (args["order"] == "recent")
        sql += "(SELECT max(r.rowid) FROM edition e JOIN book_file f ON f.edition_id=e.id "
               "JOIN import_receipt r ON r.file_id=f.id WHERE e.work_id=w.id) DESC NULLS LAST,";
    sql += "s.name_key='books' DESC,s.position NULLS LAST,s.name_key,w.position NULLS LAST,w.title COLLATE NOCASE,w.id";

    // Keep count and page in the same snapshot. Only free text needs a
    // Unicode-aware pass in Qt. SQLite's built-in NOCASE handles ASCII.
    int total = 0;
    if (text.isEmpty()) {
        auto count = db.query("SELECT count(*) FROM work w" + where,bindings);
        count.next();
        total = count.value(0).toInt();
        sql += " LIMIT ? OFFSET ?";
        bindings << limit << offset;
    }
    const auto fields = args["fields"].toArray();
    Array items;
    auto rows = db.query(sql,bindings);
    while (rows.next()) {
        if (!text.isEmpty()) {
            const auto matches = [&](const QString &field) {
                return rows.value(field).toString().contains(text,Qt::CaseInsensitive);
            };
            if (!matches("title") && !matches("author") && !matches("collection") && !matches("series")
                && !matches("paths")) {
                const auto tags = QJsonDocument::fromJson(rows.value("tags").toByteArray()).array();
                if (std::none_of(tags.begin(),tags.end(),[&](const QJsonValue &tag) {
                        return tag.toString().contains(text,Qt::CaseInsensitive);
                    }))
                    continue;
            }
            if (total++ < offset || items.size() >= limit)
                continue;
        }
        auto item = row(rows);
        item.remove("paths");
        item["needs_review"] = item["needs_review"].toInt() != 0;
        if (args.contains("fields")) {
            for (const auto &key : item.keys())
                if (key != "work_id" && key != "revision" && key != "title" && !fields.contains(key))
                    item.remove(key);
        } else {
            item.remove("section_id");
            item.remove("position");
            item.remove("preferred_file");
            if (item["release_watch"].isNull()) item.remove("release_watch");
            if (!item["needs_review"].toBool()) item.remove("needs_review");
            if (item["tags"].toArray().isEmpty()) item.remove("tags");
            for (const auto &key : {"author","series","sequence"})
                if (item[key].toString().isEmpty()) item.remove(key);
        }
        items.append(item);
    }
    return pageResult(items,total,offset,limit);
}

QJsonObject Curation::inspect(Catalog &db, const QString &id, const Object &args) const
{
    auto fields = bookFields;
    if (args["include_notes"].toBool())
        fields += ",w.notes,w.curation_note ";
    auto results = db.query(fields + "FROM work w JOIN section s ON w.section_id=s.id WHERE w.id=?", {id});
    if (!results.next())
        fail("Unknown work_id " + id + ". Refresh with search_library.");
    auto work = row(results);
    const auto art = db.coverDetails(id);
    if (!art.isEmpty()) work["custom_cover"] = art;
    Array files;
    const bool hasBibliography = db.query("SELECT 1 FROM sqlite_master WHERE type='table' AND name='bibliography'").next();
    QString filesSql = "SELECT f.id file_id,e.id edition_id,f.original_name,f.size,o.original_path ";
    if (hasBibliography)
        filesSql += ",(SELECT fields FROM bibliography WHERE edition_id=e.id) bibliography ";
    if (args["include_origin"].toBool())
        filesSql += ",coalesce(o.metadata,'{}') metadata ";
    if (args["include_quality"].toBool())
        filesSql += ",lower(hex(f.sha256)) import_sha256, "
                    "(SELECT r.rowid FROM import_receipt r WHERE r.file_id=f.id) import_order ";
    auto rows = db.query(filesSql + "FROM edition e JOIN book_file f ON f.edition_id=e.id "
                         "LEFT JOIN file_origin o ON o.file_id=f.id WHERE e.work_id=? ORDER BY f.id", {id});
    while (rows.next()) {
        auto file = row(rows);
        const auto fileId = file["file_id"].toString();
        if (hasBibliography) {
            const auto fields = QJsonDocument::fromJson(file.take("bibliography").toString().toUtf8()).object();
            if (!fields.isEmpty()) file["bibliography"] = fields;
        }
        if (!args["include_quality"].toBool())
            file["available"] = !db.filePath(fileId).isEmpty();
        if (args["include_progress"].toBool()) {
            Array marks;
            auto m = db.query("SELECT source,locator,observed_at,fallback,spine_path,lower(hex(section_sha256)) AS section_sha256 "
                              "FROM progress WHERE file_id=? ORDER BY julianday(observed_at) DESC,source",{fileId});
            while (m.next())
                marks.append(row(m));
            file["progress"] = marks;
        }
        Array acquisitions;
        auto matched = db.query("SELECT release_id,title,metadata FROM acquisition WHERE file_id=?", {fileId});
        while (matched.next())
            acquisitions.append(row(matched));
        file["acquisitions"] = acquisitions;
        files.append(file);
    }
    work["files"] = files;
    return work;
}

QJsonObject Curation::read(Catalog &db, const QString &tool, const Object &args) const
{
    if (tool == "search_library")
        return search(db,args);
    if (tool == "inspect_book") {
        if (args.contains("work_id") == args.contains("work_ids"))
            fail("Supply either work_id or work_ids from search_library.");
        if (args.contains("work_id"))
            return inspect(db,args["work_id"].toString(),args);
        Array items;
        for (const auto &id : args["work_ids"].toArray())
            items.append(inspect(db,id.toString(),args));
        return {{"items",items}};
    }
    QString sql;
    const auto scope = args["scope"].toString("pending");
    if (tool == "manage_collections") {
        sql = "SELECT s.id section_id,s.name,s.position,s.revision,count(w.id) works FROM shelves s "
              "LEFT JOIN work w ON w.section_id=s.id GROUP BY s.id "
              "ORDER BY s.name_key='books' DESC,s.position NULLS LAST,s.name_key";
    } else if (args.contains("shelf_id")) {
        return one(db.query("SELECT id shelf_id,original_path,title,kind,release_watch,metadata,body,revision "
                            "FROM shelf_note WHERE id=?", {args["shelf_id"].toString()}));
    } else if (scope == "pending") {
        if (args.contains("watch"))
            fail("Watch filters apply to shelves or books.");
        sql = releaseFields + "ORDER BY json_extract(d.metadata,'$.release_date'),p.id";
    } else if (scope == "shelves") {
        sql = "SELECT id shelf_id,original_path,title,kind,release_watch,revision FROM shelf_note ORDER BY original_path";
    } else {
        sql = "SELECT id work_id,title,series,author,release_watch,revision FROM work "
              "WHERE release_watch IS NOT NULL ORDER BY title,id";
    }
    const auto search = args["query"].toString().trimmed();
    const int offset = args["offset"].toInt(), limit = args["limit"].toInt(25);
    Array results;
    int total = 0;
    auto rows = tool == "manage_collections" ? db.queryShelves(sql) : db.query(sql);
    const auto today = QDate::currentDate();
    while (rows.next()) {
        auto item = row(rows);
        if (args.contains("watch") && item["release_watch"] != args["watch"])
            continue;
        if (!search.isEmpty()) {
            QStringList values;
            for (const auto &field : {"title","author","series","name","original_path"})
                values << item.value(field).toString();
            const auto metadata = item.value("metadata").toObject();
            for (const auto &key : {"author","shelf","bookshelf","kind"})
                values << metadata.value(key).toString();
            if (!values.join('\n').contains(search,Qt::CaseInsensitive))
                continue;
        }
        if (total++ < offset || results.size() >= limit)
            continue;
        if (item.contains("release_id")) {
            const auto date = item.value("metadata")["release_date"].toString();
            const auto day = QDate::fromString(date,Qt::ISODate);
            item["timing"] = date.size() != 10 || !day.isValid() ? "imprecise"
                            : day < today ? "past" : "upcoming";
        }
        results.append(item);
    }
    return pageResult(results,total,offset,limit);
}

QJsonObject Curation::change(Catalog &db, const QString &tool, const Object &args, Catalog::CoverEdit &artwork) const
{
    const bool apply = args.contains("preview_token");
    const auto request = args["request_id"].toString();
    Object intent{{"tool",tool},{"arguments",args}};
    const auto hash = digest(intent);
    if (apply) {
        auto previous = db.query("SELECT intent,result FROM curation_receipt WHERE request_id=?", {request});
        if (previous.next()) {
            if (previous.value(0).toByteArray() != hash)
                fail("request_id already used for different arguments.");
            return QJsonDocument::fromJson(previous.value(1).toByteArray()).object();
        }
        auto fields = args;
        fields.remove("preview_token");
        fields.remove("request_id");
        intent["arguments"] = fields;
    }

    auto patch = args["patch"].toObject();
    const auto expected = args["expected_revision"].toInteger();
    const bool collection = tool == "manage_collections";
    const bool book = tool == "update_metadata";
    const bool close = tool == "reconcile_holdings";
    const bool shelf = args.contains("shelf_id");
    const QString key = collection ? "section_id" : book ? "work_id" : shelf ? "shelf_id" : "release_id";
    const bool create = !args.contains(key);
    const auto id = create ? QUuid::createUuidV5(QUuid(libraryId),digest(intent)).toString(QUuid::WithoutBraces)
                           : args[key].toString();
    Object before, context;
    if (create) {
        if (db.generation() != expected)
            fail("Stale library generation. Refresh before creating.");
    } else {
        if (collection)
            before = one(db.queryShelves("SELECT name,position,revision FROM shelves WHERE id=?", {id}));
        else if (book)
            before = one(db.query("SELECT title,author,series,sequence,tags,position,notes,curation_note,"
                                  "release_watch,section_id,preferred_file,revision FROM work WHERE id=?", {id}));
        else if (shelf)
            before = one(db.query("SELECT title,release_watch,revision FROM shelf_note WHERE id=?", {id}));
        else {
            before = one(db.query(releaseFields + "WHERE p.id=?", {id}));
            const auto metadata = before.take("metadata").toObject();
            before = combined(metadata,before);
        }
        if (before["revision"].toInteger() != expected)
            fail("Stale revision. Refresh the record and preview again.");
    }
    if (collection) {
        auto name = patch.value("name").toString(before.value("name").toString()).trimmed()
                         .normalized(QString::NormalizationForm_C);
        if (name.isEmpty())
            fail("A new collection needs a name.");
        if (name.toCaseFolded() == "books" || before["name"].toString().toCaseFolded() == "books")
            fail("Books is the fixed default collection. Choose a different collection name.");
        if (patch.contains("name"))
            patch["name"] = name;
        if (db.query("SELECT 1 FROM section WHERE name_key=? AND id<>?",{name.toCaseFolded(),id}).next())
            fail("That collection already exists.");
    } else if (book) {
        if (patch.contains("section_id"))
            context["destination"] = one(db.queryShelves("SELECT name,revision FROM shelves WHERE id=?",
                                                 {patch["section_id"].toString()}));
        if (patch.contains("preferred_file")) {
            const auto file = patch["preferred_file"].toString();
            context["file"] = one(db.query("SELECT f.original_name,e.id edition_id FROM book_file f "
                                          "JOIN edition e ON f.edition_id=e.id WHERE f.id=? AND e.work_id=?", {file,id}));
            if (db.filePath(file).isEmpty())
                fail("Preferred file unavailable.");
        }
    } else if (shelf) {
        if (args.contains("release_id") || patch.size() != 1 || !patch.contains("release_watch"))
            fail("Use only release_watch to change a shelf watch.");
    } else if (close) {
        const auto file = args["file_id"].toString();
        const auto holding = one(db.query("SELECT w.title,w.author,w.revision,w.series,w.sequence,f.original_name,"
                                         "f.edition_id,f.id file_id FROM book_file f JOIN edition e ON e.id=f.edition_id "
                                         "JOIN work w ON e.work_id=w.id WHERE f.id=? AND e.id=? AND w.id=?",
                                         {file,args["edition_id"].toString(),args["work_id"].toString()}));
        if (args["work_revision"] != holding["revision"] || args["kind"] != before.value("kind")
            || db.filePath(file).isEmpty())
            fail("Holding unavailable, changed, or release kind differs. Review the match.");
        context = {{"holding",holding},{"pending_release",before}};
    } else {
        if (patch.contains("release_watch"))
            fail("Use a shelf_id or update_metadata to change a watch.");
        if (create && !patch.contains("local_status"))
            patch["local_status"] = "missing";
        const auto release = combined(before,patch);
        const auto checked = release["last_checked"].toString();
        const QUrl source(release["source_url"].toString(), QUrl::StrictMode);
        if (!release.contains("title") || !release.contains("kind") ||
            !validDate(release["release_date"].toString()) || checked.size() != 10 || !validDate(checked)
            || (source.scheme() != "https" && source.scheme() != "http") || source.host().isEmpty()
            || !source.userInfo().isEmpty())
            fail("Provide title, kind, a release date, source URL and full last_checked date.");
        if (release["local_status"] == "acquired")
            fail("Use reconcile_holdings to record an acquisition.");
    }
    Object diff;
    auto fields = patch.take("bibliography").toObject();
    const auto edition = fields.take("edition_id").toString();
    Object bibliography;
    if (!edition.isEmpty()) {
        if (!db.query("SELECT 1 FROM edition WHERE id=? AND work_id=?",{edition,id}).next())
            fail("Choose an edition belonging to this work.");
        if (db.query("SELECT 1 FROM sqlite_master WHERE type='table' AND name='bibliography'").next()) {
            auto prior = db.query("SELECT fields FROM bibliography WHERE edition_id=?",{edition});
            if (prior.next()) bibliography = QJsonDocument::fromJson(prior.value(0).toByteArray()).object();
        }
        const auto previous = bibliography;
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            auto value = it.value().toString().trimmed();
            const auto key = it.key();
            if (value.isEmpty()) {
                bibliography.remove(key);
                continue;
            }
            if (key == "isbn") {
                value = normalizedIsbn(value);
                if (value.isEmpty()) fail("Supply a valid ISBN-10 or ISBN-13.");
            } else if (key.startsWith("openlibrary_")) {
                static const QRegularExpression pattern("^OL[0-9]{1,15}[WM]$");
                if (!pattern.match(value).hasMatch() || !value.endsWith(key == "openlibrary_work" ? 'W' : 'M'))
                    fail("Supply an OL…W work ID or OL…M edition ID in the corresponding field.");
            }
            bibliography[key] = value;
        }
        if (bibliography != previous)
            diff["bibliography"] = Object{{"edition_id",edition},{"from",previous},{"to",bibliography}};
    }
    const auto cover = patch.take("cover").toString();
    Object publication;
    auto image = staged;
    if (!cover.isEmpty()) {
        if (cover != staged.key())
            fail("Preview the cover again and supply its sha256 in this session.");
        const auto preferred = patch.value("preferred_file").toString(before["preferred_file"].toString());
        publication = db.planCover(id,preferred,image,artwork);
        const auto previous = db.coverDetails(id);
        if (previous["sha256"] == image.key() && previous["storage"].isString() &&
            previous["file_id"].toString() == publication["file_id"].toString() &&
            previous["epub_sha256"].toString() == publication["source_sha256"].toString())
            fail("This cover is already selected.");
        diff["cover"] = Object{{"from",previous},{"to",image.details()}};
    }
    for (auto field = patch.begin(); field != patch.end(); ++field) {
        if (field.value() != before.value(field.key()))
            diff[field.key()] = Object{{"from",before.value(field.key()).isUndefined()
                                                ? QJsonValue(QJsonValue::Null) : before.value(field.key())},
                                       {"to",field.value()}};
    }
    if (diff.isEmpty() && !close)
        fail("No fields would change.");
    const auto next = create ? qint64(1) : expected + 1;
    Object preview{{key,id},{"action",close ? "acquire" : create ? "create" : "update"},
                   {"changes",diff},{"context",context},{"file_changes",Array{}}};
    if (!cover.isEmpty()) preview["file_changes"] = Array{publication};
    const auto token = QString::fromLatin1(digest({{"intent",intent},{"preview",preview}}).toHex());
    if (!apply) {
        preview["preview_token"] = token;
        return preview;
    }
    if (token != args["preview_token"])
        fail("Preview no longer matches. Preview these arguments again.");

    const auto value = combined(before,patch);
    if (collection) {
        const auto name = value["name"].toString();
        db.query("INSERT INTO section(name_key,name,position,id,revision) VALUES (?,?,?,?,?) "
                 "ON CONFLICT(id) DO UPDATE SET name_key=excluded.name_key,name=excluded.name,"
                 "position=excluded.position,revision=excluded.revision",
                 {name.toCaseFolded(),name,value["position"].toVariant(),id,next});
    } else if (book) {
        // Only columns approved by update_metadata's closed patch schema reach this list.
        if (patch.contains("section_id"))
            db.ensureDestination(patch["section_id"].toString());
        if (!cover.isEmpty())
            db.writeCover(id,image,publication,request,artwork);
        if (diff.contains("bibliography")) {
            db.query("CREATE TABLE IF NOT EXISTS bibliography (edition_id TEXT PRIMARY KEY REFERENCES edition,"
                     "fields TEXT NOT NULL CHECK(json_type(fields)='object')) STRICT");
            if (bibliography.isEmpty()) db.query("DELETE FROM bibliography WHERE edition_id=?",{edition});
            else db.query("INSERT INTO bibliography VALUES (?,?) ON CONFLICT(edition_id) DO UPDATE SET fields=excluded.fields",
                          {edition,QString::fromUtf8(json(bibliography))});
        }
        QStringList sets{"revision=revision+1"};
        QVariantList values;
        for (auto field = patch.begin(); field != patch.end(); ++field) {
            sets << field.key() + "=?";
            values << (field.key() == "tags"
                       ? QVariant(QString::fromUtf8(QJsonDocument(field.value().toArray()).toJson(QJsonDocument::Compact)))
                       : field.value().toVariant());
        }
        values << id;
        db.query("UPDATE work SET " + sets.join(',') + " WHERE id=?",values);
    } else if (shelf) {
        db.query("UPDATE shelf_note SET release_watch=?,revision=revision+1 WHERE id=?",
                 {value["release_watch"].toString(),id});
    } else if (close) {
        db.recordAcquisition(id,expected,args["file_id"].toString());
    } else {
        auto metadata = value;
        metadata.remove("revision");
        metadata.remove("release_id");
        const auto title = metadata.take("title").toString();
        db.query("INSERT INTO pending_release(id,title,revision) VALUES (?,?,?) ON CONFLICT(id) DO UPDATE "
                 "SET title=excluded.title,revision=excluded.revision", {id,title,next});
        db.query("INSERT INTO release_detail VALUES (?,?) ON CONFLICT(release_id) DO UPDATE "
                 "SET metadata=excluded.metadata",{id,QString::fromUtf8(json(metadata))});
    }
    db.query("UPDATE library SET generation=generation+1");
    Object receipt{{"action",preview["action"]},{key,id},{"generation",db.generation()},{"request_id",request}};
    if (close)
        receipt["file_id"] = args["file_id"];
    else
        receipt["revision"] = next;
    db.query("INSERT INTO curation_receipt VALUES (?,?,?)",{request,hash,QString::fromUtf8(json(receipt))});
    return receipt;
}
