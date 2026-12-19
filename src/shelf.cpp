#include "shelf.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QFile>
#include <QFutureWatcher>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QSet>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <optional>

Shelf::Shelf(Covers *covers) : covers(covers)
{
    // SQLite uses a rollback journal. Coalesce database writes until the
    // transaction has settled, including changes from a separate MCP client.
    debounce.setSingleShot(true);
    debounce.setInterval(180);
    connect(&updates,&QFileSystemWatcher::fileChanged,this,&Shelf::requestRefresh);
    connect(&debounce,&QTimer::timeout,this,[this] {
        if (loading || refreshing || folder.isEmpty()) return;
        refreshPending = false;
        load(folder,false,{},{},true);
    });
    // Notifications can be dropped, especially on mounted storage. Only
    // materialize a shelf when its generation actually changed.
    recheck.setTimerType(Qt::VeryCoarseTimer);
    recheck.setInterval(5000);
    connect(&recheck,&QTimer::timeout,this,&Shelf::requestRefresh);
}

void Shelf::requestRefresh()
{
    if (folder.isEmpty()) return;
    refreshPending = true;
    // The first event sets a deadline. Ongoing writes must not postpone it.
    if (!loading && !refreshing && !debounce.isActive()) debounce.start();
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
                                  {"lookupId",book.lookupId},
                                  {"series",book.series},{"sequence",book.sequence},
                                  {"epub",book.path.endsWith(".epub",Qt::CaseInsensitive)},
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
    refreshing = refresh;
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
        refreshing = false;
        if (refresh && result.snapshot) emit aboutToRefresh();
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
                refreshPending = true;
                recheck.start();
                refreshError.clear();
                QSettings().setValue("lastLibrary", folder);
            }
        }
        if (loading) {
            loading = false;
            emit busyChanged();
        }
        if (result.snapshot) {
            emit changed();
            if (refresh) emit refreshed();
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
        // A rejected edit may have superseded a read of the winning edit.
        if (refreshPending || (!refresh && !result.snapshot)) requestRefresh();
        const auto message = result.errors.join('\n');
        if (!refresh || message != refreshError) {
            if (refresh) refreshError = message;
            if (!message.isEmpty()) emit problem(message);
        }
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

static bool openCalibreViewer(const QString &path)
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
    return false;
}

// The portal may send Response before its method reply reaches us. Subscribe
// using the prescribed handle_token path first, then support older portals
// that assigned their own request path.
class ReaderChooser : public QObject {
    Q_OBJECT
public:
    ReaderChooser(Shelf *owner, const QString &fileId)
        : QObject(owner), shelf(owner), id(fileId), library(owner->identity()) {}

    void show(const QDBusUnixFileDescriptor &fd, bool writable)
    {
        const QString token = "library_" + QUuid::createUuid().toString(QUuid::Id128);
        const QString sender = bus.baseService().mid(1).replace('.','_');
        if (!bus.isConnected() || !subscribe("/org/freedesktop/portal/desktop/request/"+sender+"/"+token))
            return failed();
        auto message = QDBusMessage::createMethodCall(service,"/org/freedesktop/portal/desktop",
                                                       "org.freedesktop.portal.OpenURI","OpenFile");
        message << QString{} << QVariant::fromValue(fd)
                << QVariantMap{{"ask",true},{"writable",writable},{"handle_token",token}};
        auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message),this);
        connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher] {
            QDBusPendingReply<QDBusObjectPath> reply = *watcher;
            watcher->deleteLater();
            if (reply.isError() || (reply.value().path() != request && !subscribe(reply.value().path())))
                failed();
        });
    }

private slots:
    void response(uint status, const QVariantMap &)
    {
        if (status == 0 && shelf->identity() == library) shelf->markOpened(id);
        if (status > 1) return failed();
        deleteLater();
    }
private:
    bool subscribe(const QString &path)
    {
        if (!request.isEmpty())
            bus.disconnect(service,request,interface,"Response",this,SLOT(response(uint,QVariantMap)));
        request = path;
        return bus.connect(service,path,interface,"Response",this,SLOT(response(uint,QVariantMap)));
    }
    void failed()
    {
        if (shelf->identity() == library) emit shelf->problem("Could not open the KDE application chooser.");
        deleteLater();
    }
    Shelf *shelf;
    QString id, library, request;
    const QString service = "org.freedesktop.portal.Desktop";
    const QString interface = "org.freedesktop.portal.Request";
    QDBusConnection bus = QDBusConnection::sessionBus();
};

void Shelf::launch(const QString &fileId) { dispatch(fileId,Destination::Default); }
void Shelf::openIn(const QString &fileId) { dispatch(fileId,Destination::Chooser); }
void Shelf::openCalibre(const QString &fileId) { dispatch(fileId,Destination::Calibre); }

void Shelf::exportEpub(const QString &fileId, const QUrl &destination)
{
    const auto directory = folder, identity = libraryId;
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcher<QString>::finished,this,[=,this] {
        const auto error = watcher->result();
        watcher->deleteLater();
        if (!error.isEmpty() && identity == libraryId) emit problem(error);
    });
    watcher->setFuture(QtConcurrent::run(&jobs,[=] {
        try {
            Catalog(directory,Catalog::Access::ReadOnly,identity).exportEpub(fileId,destination.toLocalFile());
            return QString{};
        } catch (const std::exception &e) { return QString::fromUtf8(e.what()); }
    }));
}

void Shelf::markOpened(const QString &fileId)
{
    for (const auto &book : std::as_const(books)) {
        if (book.fileId == fileId && newBooks.contains(book.workId)) {
            updateNewBooks(book.workId);
            emit changed();
            break;
        }
    }
}

void Shelf::dispatch(const QString &fileId, Destination destination)
{
    // A busy SQLite file can wait for seconds. Resolve the edition, open
    // its descriptor and locate any external viewer away from the event loop.
    struct Result {
        QString path, error;
        QDBusUnixFileDescriptor descriptor;
        bool writable = false;
    };
    const QString root = folder, library = libraryId;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher,&QFutureWatcher<Result>::finished,this,[=,this] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (library != libraryId || root != folder) return;
        if (!result.error.isEmpty()) return emit problem(result.error);
        if (destination == Destination::Calibre) return markOpened(fileId);
        if (result.descriptor.isValid())
            return (new ReaderChooser(this,fileId))->show(result.descriptor,result.writable);
        for (const auto &book : std::as_const(books)) {
            if (book.fileId == fileId)
                return emit readerRequested(fileId,result.path,book.title,book.author,root,library);
        }
        emit problem("The book is no longer in this library.");
    });
    watcher->setFuture(QtConcurrent::run(&jobs,[=] {
        Result result;
        try {
            Catalog catalog(root,Catalog::Access::ReadOnly,library);
            result.path = catalog.filePath(fileId);
            if (result.path.isEmpty()) {
                result.error = "Could not open the book. Check the library and the reader.";
            } else if (destination == Destination::Calibre) {
                if (!openCalibreViewer(result.path))
                    result.error = "Could not launch Calibre. Choose Open in… to use another reader.";
            } else {
                const auto format = QFileInfo(result.path).suffix().toLower();
                if (destination == Destination::Default &&
                    (format == "epub" || format == "fb2" || format == "mobi")) return result;
                QFile file(result.path);
                result.writable = file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly);
                if (result.writable || file.open(QIODevice::ReadOnly))
                    result.descriptor.setFileDescriptor(file.handle());
                if (!result.descriptor.isValid()) result.error = "Could not open the book for the KDE chooser.";
            }
        } catch (const std::exception &e) {
            result.error = QString::fromUtf8(e.what());
        }
        return result;
    }));
}

#include "shelf.moc"
