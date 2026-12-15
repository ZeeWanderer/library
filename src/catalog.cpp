module;

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimeZone>
#include <QUrl>
#include <QUuid>
#include <QVariant>
#include <algorithm>
#include <functional>
#include <optional>
#include <stdexcept>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

module library.catalog;
import library.coverimage;
import library.epub;

namespace {
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }
const QStringList formats{"epub","pdf","cbz","fb2","mobi","azw3","djvu","cbr"};
const auto pendingName = QStringLiteral(".publish-pending.json");

// A path alone cannot identify a file across a mount or directory swap.
QString fileIdentity(const QString &path)
{
#ifdef Q_OS_UNIX
    struct stat info;
    if (::lstat(QFile::encodeName(path).constData(), &info) == 0 && S_ISREG(info.st_mode))
        return QString::number(info.st_dev) + "/" + QString::number(info.st_ino);
#else
    const QFileInfo info(path);
    if (info.isFile() && !info.isSymLink() && info.birthTime().isValid())
        return QString::number(info.birthTime().toMSecsSinceEpoch());
#endif
    fail("Cannot verify the identity of a library file.");
}

void syncDirectory(const QString &path)
{
#ifdef Q_OS_UNIX
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        fail("Cannot open the library directory for synchronization.");
    const int result = ::fsync(fd);
    ::close(fd);
    if (result != 0)
        fail("Cannot synchronize the library directory.");
#else
    Q_UNUSED(path);
#endif
}

QString databasePath(const QString &root)
{
    if (root.isEmpty() || !QFileInfo(root).isDir())
        fail("Choose an existing library directory.");
    const QFileInfo file(QDir(root).filePath("catalog.sqlite"));
    if (file.isSymLink())
        fail("The catalog must be a regular file.");
    return file.absoluteFilePath();
}

QString makeDirectory(const QDir &root, const QString &relative)
{
    QDir current(root);
    for (const auto &name : relative.split('/')) {
        const auto path = current.absoluteFilePath(name);
        const QFileInfo entry(path);
        if (name.isEmpty() || name == "." || name == ".." || entry.isSymLink()
            || (!entry.exists() && !current.mkdir(name))
            || !current.cd(name) || current.canonicalPath() != path)
            fail("Cannot create a safe directory inside the library.");
    }
    return current.absolutePath();
}

QByteArray sha(const QByteArray &bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}
}

Catalog::Connection::Connection(const QString &path, bool initialize, bool readOnly)
{
    if (!initialize && !QFileInfo(path).isFile())
        fail("No catalog.sqlite found. Select a managed .library folder.");
    db = QSqlDatabase::addDatabase("QSQLITE", uuid());
    // SQLite mode=rw prevents a vanished library from being silently recreated.
    auto uri = QUrl::fromLocalFile(path);
    uri.setQuery(initialize ? "mode=rwc" : readOnly ? "mode=ro" : "mode=rw");
    db.setDatabaseName(uri.toString(QUrl::FullyEncoded));
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=3000")
                         + (readOnly ? ";QSQLITE_OPEN_READONLY" : ""));
    if (!db.open()) {
        const auto name = db.connectionName();
        const auto message = db.lastError().text();
        db = {};
        QSqlDatabase::removeDatabase(name);
        fail(message);
    }
}

Catalog::Connection::~Connection()
{
    const auto name = db.connectionName();
    db.close();
    db = {};
    QSqlDatabase::removeDatabase(name);
}

QSqlQuery Catalog::query(const QString &sql, const QVariantList &args) const
{
    QSqlQuery q(connection.db);
    if (!q.prepare(sql))
        fail(q.lastError().text());
    for (const auto &arg : args)
        q.addBindValue(arg);
    if (!q.exec())
        fail(q.lastError().text());
    return q;
}

QString Catalog::create(const QString &path)
{
    const QFileInfo info(path);
    if (path.isEmpty() || info.exists() || info.isSymLink() || !info.dir().exists())
        fail("Choose a new library name in an existing directory.");
    QTemporaryDir stage(info.dir().absoluteFilePath(".library-create-XXXXXX"));
    if (!stage.isValid())
        fail(stage.errorString());
    QString id;
    {
        Catalog fresh(stage.path(), true);
        fresh.refreshInstructions();
        id = fresh.id();
    }
    if (!info.dir().rename(stage.path(), info.absoluteFilePath()))
        fail("Could not publish the new library.");
    stage.setAutoRemove(false);
    return id;
}

Catalog::Catalog(const QString &path, Access access, const QString &expectedId)
    : Catalog(path, false, access, expectedId) {}

Catalog::Catalog(const QString &path, bool initialize, Access access, const QString &expectedId)
    : root(QFileInfo(path).canonicalFilePath()),
      connection(databasePath(path), initialize, access == Access::ReadOnly), mode(access)
{
    databaseIdentity = fileIdentity(root.filePath("catalog.sqlite"));
    query("PRAGMA foreign_keys=ON");
    if (initialize) {
        makeDirectory(root, "books");
        makeDirectory(root, "attachments/covers");
        makeDirectory(root, "attachments/files");
        QFile schema(":/catalog.sql");
        if (!schema.open(QIODevice::ReadOnly))
            fail(schema.errorString());
        query("BEGIN IMMEDIATE");
        for (const auto &statement : QString::fromUtf8(schema.readAll()).split(';')) {
            if (!statement.trimmed().isEmpty())
                query(statement);
        }
        query("INSERT INTO library VALUES (1, ?)", {uuid()});
        query("COMMIT");
    }
    auto scalar = [this](const QString &sql) {
        auto result = query(sql);
        if (!result.next())
            fail("Missing catalog metadata.");
        return result.value(0);
    };
    const auto version = scalar("PRAGMA user_version").toInt();
    if (scalar("PRAGMA application_id").toInt() != 0x4c494252 || version < 1 || version > 2)
        fail("Unrecognized or unsupported library format.");
    if (!scalar("PRAGMA foreign_keys").toBool())
        fail("SQLite foreign keys are unavailable.");
    libraryId = scalar("SELECT id FROM library WHERE singleton=1").toString();
    if (QUuid(libraryId).isNull())
        fail("Invalid library identity.");
    if (!expectedId.isEmpty() && libraryId != expectedId)
        fail("The library at this location changed. Reopen it first.");
    if (version == 1) {
        if (access != Access::Desktop)
            fail("Open the library in the desktop application to upgrade its catalog first.");
        QFile upgrade(":/catalog-v2.sql");
        if (!upgrade.open(QIODevice::ReadOnly))
            fail(upgrade.errorString());
        query("BEGIN IMMEDIATE");
        try {
            // Another opener may have upgraded while this connection waited.
            if (scalar("PRAGMA user_version").toInt() == 1) {
                for (const auto &statement : QString::fromUtf8(upgrade.readAll()).split(';'))
                    if (!statement.trimmed().isEmpty())
                        query(statement);
            }
            query("COMMIT");
        } catch (...) {
            connection.db.rollback();
            throw;
        }
    }
    const QFileInfo pending(root.filePath(pendingName));
    if (access == Access::Desktop && (pending.exists() || pending.isSymLink())) {
        QLockFile lock(root.filePath(".publish.lock"));
        if (!lock.tryLock(3000))
            fail("The library is busy.");
        checkIdentity();
        recoverPublication();
    }
}

void Catalog::checkIdentity() const
{
    if (root.canonicalPath() != root.absolutePath()
        || fileIdentity(root.filePath("catalog.sqlite")) != databaseIdentity)
        fail("The library folder changed. Reopen it before importing.");
    auto q = query("SELECT id FROM library WHERE singleton=1");
    if (!q.next() || q.value(0).toString() != libraryId)
        fail("The library identity changed. Reopen it before importing.");
}

// The caller holds .publish.lock. Only one publication can be between
// rename and COMMIT. Never infer ownership by scanning books or .import-*.
void Catalog::recoverPublication()
{
    QFile pending(root.filePath(pendingName));
    const QFileInfo marker(pending);
    if (!marker.exists() && !marker.isSymLink())
        return;
    if (!marker.isFile() || marker.isSymLink() || marker.size() > 4096
        || !pending.open(QIODevice::ReadOnly))
        fail("Cannot read the interrupted import record.");
    const auto data = QJsonDocument::fromJson(pending.readAll()).object();
    pending.close();
    const auto id = data["file"].toString();
    const auto format = data["format"].toString();
    const auto stage = data["stage"].toString();
    static const QRegularExpression stageName(QStringLiteral(R"(\A\.import-[a-zA-Z0-9]{6}\z)"));
    if (data["version"].toInt() != 1 || data["library"].toString() != libraryId
        || QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id
        || !formats.contains(format) || !stageName.match(stage).hasMatch() || data["identity"].toString().isEmpty()
        || data["sha256"].toString().size() != 64 || data["size"].toInteger() <= 0)
        fail("Unrecognized import record. The library files were left untouched.");

    const QString relative = "books/" + id.left(2) + "/" + id + "." + format;
    auto saved = query("SELECT id,path FROM book_file WHERE id=? OR path=?", {id,relative});
    if (saved.next()) {
        // A reader can already have updated a committed EPUB in place.
        if (saved.value(0).toString() != id || saved.value(1).toString() != relative)
            fail("The interrupted import conflicts with a catalog entry.");
    } else {
        const QFileInfo published(root.absoluteFilePath(relative));
        if (published.dir().canonicalPath() != published.absolutePath())
            fail("The interrupted import directory is unavailable or changed.");
        // The record can also survive a stop immediately before rename.
        // Only consider its own stage if the final path is absent.
        const auto target = published.exists() || published.isSymLink()
            ? published : QFileInfo(root.absoluteFilePath(stage));
        if (target.exists() || target.isSymLink()) {
            const auto path = target.absoluteFilePath();
            QFile copy(path);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (!target.isFile() || target.canonicalFilePath() != path || target.size() != data["size"].toInteger()
                || fileIdentity(path) != data["identity"].toString()
                || !copy.open(QIODevice::ReadOnly) || !hash.addData(&copy)
                || hash.result().toHex() != data["sha256"].toString().toLatin1())
                fail("The interrupted copy changed. It was left untouched.");
            copy.close();
            checkIdentity();
            if (fileIdentity(path) != data["identity"].toString() || !copy.remove())
                fail("Cannot roll back the interrupted copy.");
            syncDirectory(target.absolutePath());
        }
    }
    checkIdentity();
    if (!pending.remove())
        fail("Cannot clear the interrupted import record.");
    syncDirectory(root.absolutePath());
}

QString Catalog::checkedFile(const QString &id, const QString &relative) const
{
    const QString path = root.absoluteFilePath(relative);
    const QFileInfo info(path);
    if (QUuid(id).isNull() || !relative.startsWith("books/" + id.left(2) + "/" + id + ".")
        || relative.count('/') != 2 || !info.isFile() || info.canonicalFilePath() != path)
        return {};
    return path;
}

QString Catalog::filePath(const QString &fileId) const
{
    auto q = query("SELECT path FROM book_file WHERE id=?", {fileId});
    return q.next() ? checkedFile(fileId, q.value(0).toString()) : QString{};
}

Catalog::Position Catalog::readingPosition(const QString &fileId) const
{
    auto q = query("SELECT locator,observed_at FROM progress WHERE file_id=? AND source IN "
                   "('library','embedded','viewer','legacy-cfi') "
                   "ORDER BY julianday(observed_at) DESC,source LIMIT 1",{fileId});
    return q.next() ? Position{q.value(0).toString(),q.value(1).toString()} : Position{};
}

// Reader state is not a shelf edit. Acquire SQLite's writer slot before
// validating the file, but leave work revisions and shelf generation alone.
void Catalog::writeReaderState(const QString &fileId, const std::function<void()> &write)
{
    // A busy timeout does not guarantee fairness. An uninterrupted stream
    // of turns can reacquire SQLite's writer slot before an editor wakes.
    // Yield to an announced publisher before BEGIN, never while holding SQL
    // locks. Ordinary page turns need no extra lock-file writes.
    const auto path = root.filePath(".publish.lock");
    QLockFile publisher(path);
    if (QFileInfo::exists(path) && !publisher.tryLock(3000))
        fail("The library is busy.");
    query("BEGIN IMMEDIATE");
    try {
        checkIdentity();
        if (filePath(fileId).isEmpty()) fail("The book is no longer available.");
        write();
        query("COMMIT");
    } catch (...) {
        connection.db.rollback();
        throw;
    }
}

void Catalog::saveLocation(const QString &fileId, const QString &location)
{
    if (mode != Access::Desktop || location.isEmpty())
        fail("Cannot save this reading position.");
    writeReaderState(fileId,[&] {
        // A reread can move backwards. Preserve every other source independently.
        query("INSERT INTO progress(file_id,source,locator,observed_at) VALUES (?,'library',?,?) "
              "ON CONFLICT(file_id,source) DO UPDATE SET "
              "locator=excluded.locator,observed_at=excluded.observed_at",
              {fileId, location,
               QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)});
    });
}

QVariantList Catalog::readerMarks(const QString &fileId) const
{
    QVariantList marks;
    if (!query("SELECT 1 FROM sqlite_master WHERE type='table' AND name='reader_mark'").next()) return marks;
    auto q = query("SELECT locator,kind,body FROM reader_mark WHERE file_id=? ORDER BY rowid",{fileId});
    while (q.next())
        marks << QVariantMap{{"location",q.value(0)},{"kind",q.value(1)},{"label",q.value(2)}};
    return marks;
}

void Catalog::setReaderMark(const QString &fileId, const QString &location, const QString &kind,
                            const QString &body, bool remove)
{
    if (mode != Access::Desktop || location.isEmpty() || (kind != "bookmark" && kind != "note"))
        fail("Invalid reading mark.");
    writeReaderState(fileId,[&] {
        query("CREATE TABLE IF NOT EXISTS reader_mark (file_id TEXT NOT NULL REFERENCES book_file,"
              "locator TEXT NOT NULL,kind TEXT NOT NULL,body TEXT NOT NULL,"
              "PRIMARY KEY(file_id, locator, kind)) STRICT");
        if (remove)
            query("DELETE FROM reader_mark WHERE file_id=? AND locator=? AND kind=?",{fileId,location,kind});
        else
            query("INSERT INTO reader_mark VALUES(?,?,?,?) ON CONFLICT(file_id,locator,kind) "
                  "DO UPDATE SET body=excluded.body",{fileId,location,kind,body.left(8000)});
    });
}

QString Catalog::importFile(const Import &request, QString *isbn)
{
    if (mode != Access::Desktop)
        fail("Only the desktop application can import books.");
    const QFileInfo src(request.source);
    const auto absolute = src.canonicalFilePath();
    const auto format = src.suffix().toLower();
    const QString section = request.section.trimmed().normalized(QString::NormalizationForm_C);
    if (section.isEmpty() || !src.isFile() || src.isSymLink() || !formats.contains(format)
        || absolute.startsWith(root.absolutePath() + "/"))
        fail("Choose a supported book outside this library and a collection.");

    checkIdentity();
    QFile input(absolute);
    QTemporaryFile stage(root.absoluteFilePath(".import-XXXXXX"));
    if (!input.open(QIODevice::ReadOnly) || !stage.open())
        fail("Cannot read the book or stage a copy.");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray block(256 * 1024, Qt::Uninitialized);
    while (true) {
        const auto n = input.read(block.data(), block.size());
        if (n < 0 || stage.write(block.constData(), n) != n)
            fail("Failed to copy the book. Check available space.");
        if (n == 0)
            break;
        hash.addData(QByteArrayView(block.constData(), n));
    }
    const QFileInfo after(absolute);
    if (stage.size() == 0 || stage.size() != src.size() || after.size() != src.size()
        || after.lastModified() != src.lastModified() || !stage.flush())
        fail("The source is empty or changed during import.");
#ifdef Q_OS_UNIX
    if (::fsync(stage.handle()) != 0)
        fail("Cannot synchronize the staged book.");
#endif
    stage.close();
    const auto bytes = hash.result();
    const auto key = sha(absolute.toUtf8());
    const auto intent = sha(QJsonDocument(QJsonArray{section, request.editionId, request.releaseId,
                                                      request.releaseRevision}).toJson(QJsonDocument::Compact));
    Publication book;
    if (format == "epub")
        book = readEpub(stage.fileName());
    if (isbn)
        *isbn = book.isbn;
    if (book.title.isEmpty())
        book.title = src.completeBaseName();

    QLockFile lock(root.absoluteFilePath(".publish.lock"));
    if (!lock.tryLock(3000))
        fail("The library is busy.");
    checkIdentity();
    recoverPublication();
    query("BEGIN IMMEDIATE");
    try {
        auto prior = query("SELECT source_sha256, intent, file_id FROM import_receipt WHERE source_key=?", {key});
        if (prior.next()) {
            const auto file = prior.value(2).toString();
            if (prior.value(0).toByteArray() != bytes || prior.value(1).toByteArray() != intent)
                fail("This source was already imported with different contents or settings.");
            if (filePath(file).isEmpty())
                fail("The earlier import is missing from disk.");
            prior.finish();
            query("COMMIT");
            return file;
        }
        QString edition = request.editionId;
        if (edition.isEmpty()) {
            const auto nameKey = section.toCaseFolded();
            query("INSERT INTO section(id,name,name_key) VALUES (?,?,?) ON CONFLICT(name_key) DO NOTHING",
                  {nameKey == "books" ? booksId() : uuid(), nameKey == "books" ? QStringLiteral("Books") : section, nameKey});
            auto result = query("SELECT id FROM section WHERE name_key=?", {nameKey});
            if (!result.next())
                fail("Cannot find the import collection.");
            const auto destination = result.value(0).toString();
            result.finish();
            const auto work = uuid();
            query("INSERT INTO work(id,section_id,title,author,position) VALUES (?,?,?,?,?)",
                  {work, destination, book.title, book.author.isEmpty() ? QStringLiteral("") : book.author,
                   reserveFront(destination, 1)});
            edition = uuid();
            query("INSERT INTO edition VALUES (?,?)", {edition, work});
        } else {
            auto match = query("SELECT 1 FROM edition e JOIN work w ON e.work_id=w.id "
                               "JOIN section s ON s.id=w.section_id WHERE e.id=? AND s.name_key=?",
                               {edition, section.toCaseFolded()});
            if (!match.next())
                fail("The selected edition or collection changed.");
        }
        const QString file = uuid();
        const auto folder = "books/" + file.left(2);
        const auto destination = makeDirectory(root, folder);
        const auto relative = folder + "/" + file + "." + format;
        query("INSERT INTO book_file VALUES (?,?,?,?,?,?)",
              {file, edition, relative, src.fileName(), bytes, src.size()});
        if (!request.releaseId.isEmpty())
            recordAcquisition(request.releaseId, request.releaseRevision, file);
        if (!book.locator.isEmpty())
            query("INSERT INTO progress VALUES (?, 'embedded', ?, ?)", {file, book.locator, book.timestamp});
        query("INSERT INTO import_receipt VALUES (?,?,?,?)", {key, bytes, intent, file});
        query("UPDATE library SET generation=generation+1");
        // Atomically identify our copy before it becomes visible. After
        // rename SQLite is the authority even if COMMIT reports an I/O error.
        const auto record = QJsonDocument(QJsonObject{
            {"version",1}, {"library",libraryId}, {"file",file}, {"format",format},
            {"stage",QFileInfo(stage.fileName()).fileName()},
            {"identity",fileIdentity(stage.fileName())}, {"size",src.size()},
            {"sha256",QString::fromLatin1(bytes.toHex())}
        }).toJson(QJsonDocument::Compact);
        QSaveFile pending(root.filePath(pendingName));
        if (!pending.open(QIODevice::WriteOnly) || pending.write(record) != record.size() || !pending.commit())
            fail("Cannot record the pending import.");
        syncDirectory(root.absolutePath());
        if (!stage.rename(root.absoluteFilePath(relative)))
            fail(stage.errorString());
        stage.setAutoRemove(false);
        syncDirectory(destination);
        syncDirectory(root.filePath("books"));
        query("COMMIT");
        // A leftover record after a successful commit is safe to replay.
        QFile::remove(root.filePath(pendingName));
        return file;
    } catch (...) {
        connection.db.rollback();
        throw;
    }
}

void Catalog::recordAcquisition(const QString &release, qint64 revision, const QString &file)
{
    auto saved = query("INSERT INTO acquisition SELECT p.id,?,p.title,coalesce(d.metadata,'{}') "
                       "FROM pending_release p LEFT JOIN release_detail d ON d.release_id=p.id "
                       "WHERE p.id=? AND p.revision=?", {file, release, revision});
    if (saved.numRowsAffected() != 1)
        fail("The outstanding release changed. Review the match again.");
    query("DELETE FROM pending_release WHERE id=?", {release});
}

qint64 Catalog::generation() const
{
    auto result = query("SELECT generation FROM library WHERE singleton=1");
    if (!result.next())
        fail("Missing library generation.");
    return result.value(0).toLongLong();
}

void Catalog::editShelf(qint64 expectedGeneration, const std::function<bool()> &edit)
{
    QLockFile lock(root.absoluteFilePath(".publish.lock"));
    if (!lock.tryLock(3000))
        fail("The library is busy.");
    query("BEGIN IMMEDIATE");
    try {
        checkIdentity();
        if (generation() != expectedGeneration)
            fail("The library changed. Review the selection and try again.");
        if (edit())
            query("UPDATE library SET generation=generation+1");
        query("COMMIT");
    } catch (...) {
        connection.db.rollback();
        throw;
    }
}

void Catalog::shiftCollection(const QString &name, int offset, qint64 expectedGeneration)
{
    editShelf(expectedGeneration,[&] {
        auto ordered = collections();
        const auto found = std::ranges::find(ordered, name, &Collection::name);
        const auto index = found - ordered.begin();
        if (found == ordered.end() || index == 0 || index+offset < 1 || index+offset >= ordered.size())
            fail("Choose a valid collection position.");
        if (!offset)
            return false;
        ordered.move(index,index+offset);
        // Newly created and older collections can have null or tied positions.
        // Assign stable slots, leaving unaffected revisions intact.
        for (qsizetype i = 1; i < ordered.size(); ++i) {
            const qint64 slot = i * 1024;
            query("UPDATE section SET position=?,revision=revision+1 WHERE id=? AND position IS NOT ?",
                  {slot,ordered[i].id,slot});
        }
        return true;
    });
}

void Catalog::reorderWork(const QString &work, const QString &target, qint64 expectedGeneration)
{
    editShelf(expectedGeneration,[&] {
        // Match books() and the MCP order, once per work regardless of variants.
        auto rows = query("SELECT id,position FROM work WHERE section_id="
                          "(SELECT section_id FROM work WHERE id=?) "
                          "ORDER BY position NULLS LAST,title COLLATE NOCASE,id", {work});
        QStringList ids;
        QList<QVariant> slotsInOrder;
        while (rows.next()) {
            ids.append(rows.value(0).toString());
            slotsInOrder.append(rows.value(1));
        }
        const auto from = ids.indexOf(work), to = ids.indexOf(target);
        if (from < 0 || to < 0)
            fail("Reorder books within one collection. Use Move to change collections.");
        if (from == to)
            return false;
        ids.move(from,to);
        // Preserve existing slots wherever possible. Tied and null positions
        // in older catalogs need distinct values to retain manual order.
        bool distinct = true;
        for (qsizetype i = 0; i < ids.size(); ++i)
            if (slotsInOrder[i].isNull() || (i && slotsInOrder[i] == slotsInOrder[i-1]))
                distinct = false;
        for (qsizetype i = 0; i < ids.size(); ++i) {
            if (distinct && (i < std::min(from,to) || i > std::max(from,to)))
                continue;
            const qint64 slot = distinct ? slotsInOrder[i].toLongLong() : (i+1)*1024;
            query("UPDATE work SET position=?,revision=revision+1 WHERE id=? AND position IS NOT ?",
                  {slot,ids[i],slot});
        }
        return true;
    });
}

// Imports and Move both insert at the head. Leave a gap for future additions
// when the leading slots are full, preserving the existing relative order.
qint64 Catalog::reserveFront(const QString &sectionId, qsizetype count)
{
    auto rows = query("SELECT id,position FROM work WHERE section_id=? AND position IS NOT NULL "
                      "ORDER BY position,title COLLATE NOCASE,id", {sectionId});
    if (!rows.next())
        return 1024;
    const auto first = rows.value(1).toLongLong();
    if (first >= count)
        return first - count;
    QList<QPair<QString,qint64>> displaced;
    qint64 next = 1024 + count;
    do {
        if (rows.value(1).toLongLong() >= next)
            break;
        displaced.append({rows.value(0).toString(),next++});
    } while (rows.next());
    rows.finish();
    for (const auto &[id,slot] : displaced)
        query("UPDATE work SET position=?,revision=revision+1 WHERE id=?", {slot,id});
    return 1024;
}

void Catalog::moveWorks(const QStringList &works, const QString &destination, qint64 expectedGeneration)
{
    editShelf(expectedGeneration,[&] {
        QStringList incoming;
        QSet<QString> seen;
        for (const auto &id : works) {
            if (seen.contains(id))
                continue;
            seen.insert(id);
            auto row = query("SELECT section_id FROM work WHERE id=?", {id});
            if (!row.next())
                fail("A selected book no longer exists.");
            if (row.value(0).toString() != destination)
                incoming.append(id);
        }
        if (incoming.isEmpty())
            return false;

        ensureDestination(destination);
        const auto first = reserveFront(destination, incoming.size());
        for (qsizetype i = 0; i < incoming.size(); ++i)
            query("UPDATE work SET section_id=?,position=?,revision=revision+1 WHERE id=?",
                  {destination,first+i,incoming[i]});
        return true;
    });
}

// Existing libraries may not have a Books row. Give the empty shelf a stable
// ID without writing on open, and reuse any existing Books row and its files.
QString Catalog::booksId() const
{
    return QUuid::createUuidV5(QUuid(libraryId), QByteArrayLiteral("shelf:books")).toString(QUuid::WithoutBraces);
}

QSqlQuery Catalog::queryShelves(const QString &sql, const QVariantList &args) const
{
    return query("WITH shelves AS (SELECT id,name,name_key,position,revision FROM section "
                 "UNION ALL SELECT ?,'Books','books',NULL,1 WHERE NOT EXISTS "
                 "(SELECT 1 FROM section WHERE name_key='books')) " + sql,
                 QVariantList{booksId()} + args);
}

void Catalog::ensureDestination(const QString &id)
{
    if (id == booksId())
        query("INSERT INTO section(id,name,name_key) VALUES (?,'Books','books') "
              "ON CONFLICT(name_key) DO NOTHING", {id});
    if (!query("SELECT 1 FROM section WHERE id=?", {id}).next())
        fail("The destination no longer exists.");
}

std::optional<Catalog::Snapshot> Catalog::snapshot(qint64 previous) const
{
    // A separate MCP process can commit between any two queries. Publish
    // collection names, placements and the edit guard from one SQLite view.
    query("BEGIN");
    try {
        const auto current = generation();
        std::optional<Snapshot> result;
        if (current != previous)
            result = Snapshot{current, collections(), books()};
        query("COMMIT");
        return result;
    } catch (...) {
        query("ROLLBACK");
        throw;
    }
}

QList<Collection> Catalog::collections() const
{
    QList<Collection> result;
    auto rows = queryShelves("SELECT id,name,revision FROM shelves "
                             "ORDER BY name_key='books' DESC,position NULLS LAST,name_key");
    while (rows.next())
        result.append({rows.value(0).toString(), rows.value(1).toString(), rows.value(2).toLongLong()});
    return result;
}

// Add the override table lazily. Existing v2 libraries, including read-only
// MCP sessions, need no upgrade on open. work.cover_path stays the active art.
bool Catalog::hasCoverChoices() const
{
    return query("SELECT 1 FROM sqlite_master WHERE type='table' AND name='cover_choice'").next();
}

QJsonObject Catalog::coverDetails(const QString &work) const
{
    if (hasCoverChoices()) {
        auto choice = query("SELECT metadata FROM cover_choice WHERE work_id=?", {work});
        if (choice.next())
            return QJsonDocument::fromJson(choice.value(0).toByteArray()).object();
    }
    return {};
}

// Called with the publication lock and a checked revision inside the edit.
// Never delete previously referenced data. A crash can leave a reusable,
// unreferenced object, never a committed reference to a partially written file.
void Catalog::writeCover(const QString &work, const CoverImage *image)
{
    checkIdentity();
    if (!image) {
        query("UPDATE work SET cover_path=(SELECT original_path FROM cover_choice WHERE work_id=?) WHERE id=?",
              {work,work});
        query("DELETE FROM cover_choice WHERE work_id=?", {work});
        return;
    }
    const auto path = image->path();
    const auto dir = makeDirectory(root, path.section('/',0,-2));
    const auto target = root.absoluteFilePath(path);
    const QFileInfo info(target);
    if (info.isSymLink())
        fail("Cannot replace a redirected cover.");
    if (info.exists()) {
        QFile existing(target);
        if (!info.isFile() || info.size() != image->bytes().size() || !existing.open(QIODevice::ReadOnly)
            || existing.read(CoverImage::maxBytes + 1) != image->bytes())
            fail("The existing cover is damaged. It was left untouched.");
    } else {
        QTemporaryFile stage(dir + "/.cover-XXXXXX");
        if (!stage.open() || stage.write(image->bytes()) != image->bytes().size() || !stage.flush())
            fail("Cannot stage the cover. Check available space.");
#ifdef Q_OS_UNIX
        if (::fsync(stage.handle()) != 0)
            fail("Cannot synchronize the cover.");
#endif
        stage.close();
        if (!stage.rename(target))
            fail("Could not publish the cover.");
        stage.setAutoRemove(false);
        syncDirectory(dir);
        syncDirectory(root.filePath("attachments/covers"));
    }
    query("CREATE TABLE IF NOT EXISTS cover_choice (work_id TEXT PRIMARY KEY REFERENCES work,"
          "original_path TEXT,metadata TEXT NOT NULL CHECK(json_type(metadata)='object')) STRICT");
    query("INSERT INTO cover_choice SELECT id,cover_path,? FROM work WHERE id=? "
          "ON CONFLICT(work_id) DO UPDATE SET metadata=excluded.metadata",
          {QString::fromUtf8(QJsonDocument(image->details()).toJson(QJsonDocument::Compact)),work});
    query("UPDATE work SET cover_path=? WHERE id=?", {path,work});
}

QList<Book> Catalog::books() const
{
    const bool choices = hasCoverChoices();
    const QString extra = choices ? ",c.work_id,c.original_path " : ",NULL,NULL ";
    const QString join = choices ? "LEFT JOIN cover_choice c ON c.work_id=w.id " : "";
    auto rows = query("SELECT w.id, e.id, f.id, w.title, w.author, s.name, f.path, "
                      "(SELECT locator FROM progress WHERE file_id=f.id AND source IN "
                      "('embedded','viewer','legacy-cfi') ORDER BY julianday(observed_at) DESC,source LIMIT 1),"
                      "w.series,w.sequence,w.tags,coalesce(o.original_path,f.original_name),w.cover_path,w.revision,f.sha256 " + extra +
                      "FROM work w JOIN section s ON s.id=w.section_id JOIN edition e ON e.work_id=w.id "
                      "JOIN book_file f ON f.edition_id=e.id LEFT JOIN file_origin o ON o.file_id=f.id " + join +
                      "ORDER BY s.name_key='books' DESC,s.position NULLS LAST,s.name_key,"
                      "w.position NULLS LAST,w.title COLLATE NOCASE,"
                      "w.id,(f.id=w.preferred_file) DESC,f.id");
    QList<Book> out;
    while (rows.next()) {
        auto col = [&](int i) { return rows.value(i).toString(); };
        const auto path = checkedFile(col(2),col(6));
        const auto artwork = [&](const QString &relative) -> QPair<QString,QString> {
            QString art;
            if (relative.startsWith("attachments/covers/") && QDir::cleanPath(relative) == relative) {
                QFileInfo info(root.absoluteFilePath(relative));
                if (info.isFile() && info.canonicalFilePath() == info.absoluteFilePath())
                    art = info.absoluteFilePath();
            }
            if (art.isEmpty() && !path.endsWith(".epub"))
                return {};
            const QFileInfo source(art.isEmpty() ? path : art);
            // Calibre can rewrite an EPUB after import.
            auto identity = art.isEmpty() ? rows.value(14).toByteArray() : relative.toUtf8();
            identity += ':' + QByteArray::number(source.size()) + ':'
                        + QByteArray::number(source.lastModified(QTimeZone::UTC).toMSecsSinceEpoch());
            return {art,QString::fromLatin1(sha(identity).toHex())};
        };
        const bool custom = !rows.isNull(15);
        auto active = artwork(col(12));
        const auto original = custom ? artwork(col(16)) : active;
        if (custom && active.first.isEmpty())
            active = original;
        out.append({col(0),col(1),col(2),col(3),col(4),col(5),path,col(7),
                    col(8),col(9),col(10),col(11),active.first,rows.value(13).toLongLong(),
                    active.second,custom,original.first,original.second});
    }
    return out;
}
