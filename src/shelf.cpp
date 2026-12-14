#include "shelf.h"
#include "curation.h"

#include <QDesktopServices>
#include <QFile>
#include <QFutureWatcher>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QSet>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

Shelf::Shelf(Covers *covers) : covers(covers)
{
    // SQLite uses a rollback journal. Coalesce database writes until the
    // transaction has settled, including changes from a separate MCP client.
    debounce.setSingleShot(true);
    debounce.setInterval(180);
    connect(&updates,&QFileSystemWatcher::fileChanged,this,[this] { debounce.start(); });
    connect(&debounce,&QTimer::timeout,this,[this] {
        if (loading)
            debounce.start();
        else if (!folder.isEmpty())
            load(folder,false,{},{},true);
    });
}

QStringList Shelf::collections() const
{
    QStringList names;
    for (const auto &section : sections)
        names.append(section.name);
    return names;
}

void Shelf::updateNewBooks(const QString &openedWork)
{
    // An existing library has no acquisition dates. Establish a baseline on
    // first sight, then recognize additions even while the app was closed.
    // These are local display preferences, never synthetic reading positions.
    QSettings settings;
    const QString key = "shelf/knownWorks/" + libraryId;
    const bool firstVisit = !settings.contains(key);
    const auto ids = settings.value(key).toStringList();
    QSet<QString> known(ids.begin(), ids.end());
    newBooks.clear();
    for (const Book &book : std::as_const(books)) {
        newBooks.insert(book.workId);
        if (firstVisit || !book.locator.isEmpty() || book.workId == openedWork)
            known.insert(book.workId);
    }
    newBooks.subtract(known);
    if (firstVisit || known.size() != ids.size())
        settings.setValue(key, known.values());
}

QVariantList Shelf::entriesFor(const QString &section) const
{
    QVariantList result;
    // Catalog::books groups variants by work, preferred file first. Match
    // every original filename but display only the preferred file.
    const auto matches = [this](const QString &value) {
        return value.contains(search, Qt::CaseInsensitive);
    };
    for (auto it = books.cbegin(); it != books.cend();) {
        const auto &book = *it;
        bool show = search.isEmpty() ? section == book.section
            : matches(book.title) || matches(book.author) || matches(book.section)
                || matches(book.series) || matches(book.tags);
        do {
            if (!show && !search.isEmpty())
                show = matches(it->originalPath);
            ++it;
        } while (it != books.cend() && it->workId == book.workId);
        if (!show) continue;
        result.append(QVariantMap{{"title",book.title},{"author",book.author},{"fileId",book.fileId},
                                  {"workId",book.workId},{"revision",book.revision},{"section",book.section},
                                  {"coverKey",book.coverKey},{"customCover",book.customCover},
                                  {"originalCoverKey",book.originalCoverKey},
                                  {"series",book.series},{"sequence",book.sequence},
                                  {"available",!book.path.isEmpty()},{"isNew",newBooks.contains(book.workId)}});
    }
    return result;
}

void Shelf::filter(const QString &section, const QString &query)
{
    if (selected == section && search == query)
        return;
    if (section != selected) {
        const auto row = std::ranges::find(sections, section, &Collection::name);
        if (row == sections.end())
            return;
        QSettings().setValue("shelf/collection/" + libraryId, row->id);
    }
    selected = section;
    search = query;
    emit changed();
}

void Shelf::open(const QUrl &directory)
{
    if (directory.isLocalFile())
        load(directory.toLocalFile(), false);
    else
        emit problem("Choose a local library folder.");
}

void Shelf::create(const QUrl &directory, const QString &name)
{
    auto leaf = name.trimmed();
    if (!directory.isLocalFile() || leaf.isEmpty() || leaf.contains('/') || (leaf.startsWith('.') && leaf != ".library")) {
        emit problem("Choose a local parent folder and a valid library name.");
        return;
    }
    if (!leaf.endsWith(".library"))
        leaf += ".library";
    load(QDir(directory.toLocalFile()).filePath(leaf), true);
}

void Shelf::add(const QList<QUrl> &files, const QString &section, bool checkIsbn)
{
    if (!folder.isEmpty() && !files.isEmpty())
        load(folder, false, files, section, false, {}, checkIsbn && files.size() == 1);
}

void Shelf::patch(const QString &tool, QJsonObject arguments)
{
    arguments["library_id"] = libraryId;
    const auto art = editor.selected();
    load(folder, false, {}, {}, false, [path = folder, tool, arguments, art](Catalog &) mutable {
        Curation client(path, false);
        client.stage(art);
        const auto preview = client.call(tool, arguments);
        arguments["preview_token"] = preview["preview_token"];
        arguments["request_id"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
        client.call(tool, arguments);
    });
}

void Shelf::saveCollection(const QString &original, const QString &name, qint64 snapshot)
{
    if (snapshot != generation) {
        emit problem("The library changed. Review the collections and try again.");
        return;
    }
    QJsonObject arguments{{"expected_revision", snapshot}, {"patch", QJsonObject{{"name",name}}}};
    if (!original.isEmpty()) {
        for (const auto &section : sections) {
            if (section.name == original) {
                arguments["section_id"] = section.id;
                arguments["expected_revision"] = section.revision;
                break;
            }
        }
        if (!arguments.contains("section_id")) {
            emit problem("That collection no longer exists.");
            return;
        }
    }
    patch("manage_collections", arguments);
}

void Shelf::move(const QStringList &works, const QString &destination, qint64 snapshot)
{
    if (works.isEmpty())
        return;
    for (const auto &section : sections) {
        if (section.name == destination && snapshot == generation) {
            load(folder, false, {}, {}, false, [works,id = section.id,snapshot](Catalog &catalog) {
                catalog.moveWorks(works, id, snapshot);
            });
            return;
        }
    }
    emit problem("The library changed. Review the destination and try again.");
}

void Shelf::reorderWork(const QString &work, const QString &target, qint64 snapshot)
{
    if (work == target || !search.isEmpty() || folder.isEmpty())
        return;
    load(folder, false, {}, {}, false, [work,target,snapshot](Catalog &catalog) {
        catalog.reorderWork(work,target,snapshot);
    });
}

void Shelf::shiftCollection(const QString &name, int offset, qint64 snapshot)
{
    load(folder, false, {}, {}, false, [name,offset,snapshot](Catalog &catalog) {
        catalog.shiftCollection(name,offset,snapshot);
    });
}

void Shelf::editBook(const QString &work, qint64 revision, const QVariantMap &changes)
{
    patch("update_metadata", {{"work_id",work}, {"expected_revision",revision},
                              {"patch",QJsonObject::fromVariantMap(changes)}});
}

void Shelf::load(QString path, bool create, QList<QUrl> files, QString section, bool refresh, Edit edit, bool checkIsbn)
{
    if (loading)
        return;
    // An explicit open or import can supersede a background read. A refresh
    // should neither disable the UI nor consume a user's request silently.
    const auto serial = ++loadSerial;
    if (!refresh) {
        loading = true;
        emit busyChanged();
    }
    struct Result {
        QString id;
        QString imported;
        QString isbn;
        std::optional<Catalog::Snapshot> snapshot;
        QStringList errors;
    };
    const QString expected = files.isEmpty() && !refresh && !edit ? QString{} : libraryId;
    const auto previous = generation;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, path, refresh, serial, editing = bool(edit)]() {
        auto result = watcher->future().takeResult();
        watcher->deleteLater();
        if (serial != loadSerial)
            return;
        if (result.snapshot) {
            const QString key = "shelf/collection/" + result.id;
            const auto current = std::ranges::find(sections, selected, &Collection::name);
            const auto retained = libraryId == result.id && current != sections.end()
                ? current->id : QSettings().value(key).toString();
            sections = std::move(result.snapshot->sections);
            generation = result.snapshot->generation;
            folder = path;
            libraryId = result.id;
            books = std::move(result.snapshot->books);
            // An existing curated library can have an empty Books shelf.
            // On first open show its first populated collection.
            const auto active = std::ranges::find(sections, retained, &Collection::id);
            selected = active != sections.end() ? active->name
                : books.isEmpty() ? sections.first().name : books.first().section;
            if (!result.imported.isEmpty()) {
                const auto added = std::ranges::find(books, result.imported, &Book::fileId);
                if (added != books.end()) {
                    selected = added->section;
                    const auto target = std::ranges::find(sections, selected, &Collection::name);
                    if (target != sections.end())
                        QSettings().setValue(key, target->id);
                }
            }
            updateNewBooks();
            covers->setBooks(folder,books);
            if (!refresh && !editing) {
                if (!updates.files().isEmpty())
                    updates.removePaths(updates.files());
                updates.addPath(QDir(folder).filePath("catalog.sqlite"));
                // Also catch a commit between the initial read and adding the watch.
                debounce.start();
                QSettings().setValue("lastLibrary", folder);
            }
        }
        if (loading) {
            loading = false;
            emit busyChanged();
        }
        if (result.snapshot) {
            emit changed();
            if (editing)
                emit edited();
            if (!result.isbn.isEmpty() && !result.imported.isEmpty()) {
                const auto visible = entries();
                for (const auto &row : visible) {
                    const auto entry = row.toMap();
                    if (entry["fileId"] == result.imported) {
                        emit imported(entry,result.isbn);
                        break;
                    }
                }
            }
        }
        if (!result.errors.isEmpty())
            emit problem(result.errors.join('\n'));
    });
    watcher->setFuture(QtConcurrent::run(&jobs, [=]() {
        Result result;
        try {
            if (create)
                Catalog::create(path);
            Catalog catalog(path, refresh ? Catalog::Access::ReadOnly : Catalog::Access::Desktop, expected);
            if (!refresh && !edit && files.isEmpty() && !create) {
                // A read-only folder must still open for browsing.
                try { catalog.refreshInstructions(); }
                catch (const std::exception &error) { qWarning("%s",error.what()); }
            }
            if (edit)
                edit(catalog);
            // Each import goes to the front. Reverse the batch to preserve
            // the file picker's order, including after partial failures.
            for (auto it = files.crbegin(); it != files.crend(); ++it) {
                try {
                    result.imported = catalog.importFile({it->toLocalFile(), section},checkIsbn ? &result.isbn : nullptr);
                } catch (const std::exception &e) {
                    result.errors.prepend(it->fileName() + " — " + QString::fromUtf8(e.what()));
                }
            }
            result.id = catalog.id();
            result.snapshot = catalog.snapshot(refresh ? previous : -1);
        } catch (const std::exception &e) {
            result.errors.append(QString::fromUtf8(e.what()));
        }
        return result;
    }));
}

static bool openReader(const QString &path)
{
#ifdef Q_OS_LINUX
    // Calibre keys its external annotations by filename. Give the viewer the
    // stable managed path, without a file URL or a portal document alias.
    if (path.endsWith(".epub", Qt::CaseInsensitive)) {
        const auto flatpak = QStandardPaths::findExecutable("flatpak");
        const QString desktop = "com.calibre_ebook.calibre.ebook-viewer.desktop";
        if (!flatpak.isEmpty() &&
            (!QStandardPaths::locate(QStandardPaths::ApplicationsLocation, desktop).isEmpty() ||
             QFile::exists("/var/lib/flatpak/exports/share/applications/" + desktop) ||
             QFile::exists(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                           + "/flatpak/exports/share/applications/" + desktop))) {
            if (QProcess::startDetached(flatpak, {"run", "--command=ebook-viewer",
                                                 "com.calibre_ebook.calibre", path}))
                return true;
        }
        const auto viewer = QStandardPaths::findExecutable("ebook-viewer");
        if (!viewer.isEmpty() && QProcess::startDetached(viewer, {path}))
            return true;
    }
#endif
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void Shelf::launch(const QString &fileId)
{
    try {
        Catalog catalog(folder);
        if (catalog.id() == libraryId) {
            const auto path = catalog.filePath(fileId);
            if (!path.isEmpty() && openReader(path)) {
                // External viewers have no reliable book-close callback.
                for (const auto &book : std::as_const(books)) {
                    if (book.fileId == fileId && newBooks.contains(book.workId)) {
                        updateNewBooks(book.workId);
                        emit changed();
                        break;
                    }
                }
                return;
            }
        }
        emit problem("Could not open the book. Check the library and the default reader.");
    } catch (const std::exception &e) {
        emit problem(QString::fromUtf8(e.what()));
    }
}
