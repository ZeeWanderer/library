#include "reader.h"

#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QProcess>
#include <QSettings>
#include <QThreadPool>
#include <QUuid>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>
#include <QScopeGuard>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

import library.catalog;
import library.epub;

namespace {
struct ManagedFile { QString root, libraryId, fileId; };

struct Batch {
    QHash<int,QImage> pages;
    int total = 0, resume = 1;
    PageLayout layout;
    bool preview = false, embeddedProgress = false;
    bool rtl = false, single = false, fixed = false;
    QString error, cursor, localState, title, author, warning;
    Catalog::Position upgrade;
    ManagedFile managed;
    ReadingIndex index;
    QVariantList marks;
};

// Open With can reach a managed file before the shelf does. Only recognize
// the configured library, and only when its catalog confirms the exact file.
// Never discover a catalog by walking up from an arbitrary loose ebook.
ManagedFile recognizeManagedFile(const QString &source)
{
    const QFileInfo file(QFileInfo(source).canonicalFilePath());
    const auto id = file.completeBaseName();
    if (QUuid(id).isNull()) return {};
    QSettings settings;
    const auto configured = settings.value("lastLibrary").toString();
    if (configured.isEmpty()) return {};
    const auto root = QFileInfo(configured).canonicalFilePath();
    if (root.isEmpty() || file.absolutePath() != root + "/books/" + id.left(2)) return {};
    Catalog db(root,Catalog::Access::ReadOnly);
    if (!settings.contains("shelf/knownWorks/"+db.id()) || db.filePath(id) != file.filePath())
        return {};
    return {root,db.id(),id};
}

// State writes must preserve reading order. The process owns this queue,
// so closing a window never joins a database worker on the GUI thread.
QThreadPool *statePool()
{
    static auto *pool = [] {
        auto *queue = new QThreadPool(qApp);
        queue->setMaxThreadCount(1);
        QObject::connect(qApp,&QCoreApplication::aboutToQuit,queue,[queue] { queue->waitForDone(); });
        return queue;
    }();
    return pool;
}

// A loose book has no catalog. Key its private annotations by the exact
// content so moving a file retains progress and replacing it cannot inherit it.
QString looseState(const QString &path, const QString &directory, const std::atomic_bool &stop)
{
    QFile source(path);
    if (!QFileInfo(path).isFile() || !source.open(QIODevice::ReadOnly))
        throw std::runtime_error("Cannot read this ebook.");
    QCryptographicHash digest(QCryptographicHash::Sha256);
    while (!source.atEnd()) {
        if (stop) return {};
        const auto bytes = source.read(256*1024);
        if (bytes.isEmpty()) throw std::runtime_error("Could not read the entire ebook.");
        digest.addData(bytes);
    }
    return directory+"/"+digest.result().toHex()+".ini";
}

void saveMarks(const QString &file, const QVariantList &marks)
{
    QSettings settings(file,QSettings::IniFormat);
    settings.setValue("marks",marks);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        throw std::runtime_error("Could not save local reader data.");
}

// Only at close, after the ordered local saves. Never race the renderer
// against its own source changing or rewrite a large archive per page turn.
void saveEmbedded(const QString &source, const QString &state, const TextAnchor &point, const QString &timestamp)
{
    const QFileInfo file(QFileInfo(source).canonicalFilePath());
    if (!file.isFile() || !file.isWritable()) return;
    // Even a different, unconfigured Library's managed copy is private.
    if (!QUuid(file.completeBaseName()).isNull() &&
        file.absolutePath().endsWith("/books/" + file.completeBaseName().left(2))) return;
    const auto target = QFile::encodeName(file.filePath());
    struct stat original{}, now{};
    if (::lstat(target,&original) || !S_ISREG(original.st_mode) || original.st_nlink != 1) return;
    QTemporaryDir stage(file.absolutePath()+"/.reader-XXXXXX");
    const auto copy = stage.filePath("book.epub");
    const auto directory = QFileInfo(state).absolutePath();
    if (!stage.isValid() || !QFile::copy(file.filePath(),copy) ||
        looseState(copy,directory,false) != state || !updateEpubPosition(copy,point,timestamp)) return;
    // A new byte digest must keep private notes and the exact reflow cursor.
    const auto next = looseState(copy,directory,false);
    QFile staged(copy);
    if (!staged.open(QIODevice::ReadOnly) || ::fsync(staged.handle()) || !QFile::copy(state,next)) return;
    if (::lstat(target,&now) || now.st_dev != original.st_dev || now.st_ino != original.st_ino ||
        now.st_ctim.tv_sec != original.st_ctim.tv_sec || now.st_ctim.tv_nsec != original.st_ctim.tv_nsec ||
        ::rename(QFile::encodeName(copy),target)) {
        QFile::remove(next);
        qWarning("Could not publish the updated EPUB. Progress is saved locally.");
    }
}

TextAnchor passage(const ReadingIndex &index, const QString &cursor, int page)
{
    const auto parts = cursor.split(':');
    if (parts.size() != 7 || parts.first() != "text-v2") return {};
    const int section = parts[1].toInt();
    if (section < 1 || section > index.spinePages.size()) return {};
    const auto range = index.sectionText(section);
    auto point = TextAnchor::at(range,section,parts[2].toInt());
    const int first = index.spinePages[section-1];
    if (range.isEmpty()) {
        const int count = index.spinePages.value(section,index.pages.size()+1)-first;
        point.vertical = 100.0 * (page-first) / count;
    } else if (parts[4].toInt() > 0) {
        // This leaf shares the following page's text offset. Only the first
        // leaf has a known DOM position. Keep a local cursor for later plates.
        if (page != first) return {};
        point.bodyStart = true;
    }
    return point;
}

// A full-height SVG can leave a blank leaf on either side of the
// illustration. Inspect only that bounded case, and only when the DOM
// identified one image. Coordinates on the image are local to that image.
int platePage(ReaderRenderer &worker, Batch &batch, int first, int count, const std::atomic_bool &stop)
{
    if (count == 1) return first;
    if (count > 3) return 0;
    QList<int> candidates;
    for (int page = first; page < first+count; ++page) {
        if (!batch.index.pages[page-1].isEmpty()) return 0;
        candidates << page;
    }
    auto pages = worker.paint(candidates,batch.layout,stop);
    if (pages.size() != count) return 0;
    int found = 0;
    for (auto it = pages.cbegin(); it != pages.cend(); ++it) {
        const auto &image = it.value();
        // Premultiplied RGBA is entirely zero on an untouched page.
        const auto pixels = image.constBits();
        if (std::any_of(pixels,pixels+image.sizeInBytes(),[](uchar b) { return b != 0; })) {
            if (found) return 0;
            found = it.key();
        }
    }
    if (found) batch.pages = std::move(pages);
    return found;
}

int resolveAnchor(const TextAnchor &anchor, ReaderRenderer &worker, Batch &result, const std::atomic_bool &stop)
{
    if (anchor.section <= 0) return 0;
    const auto &index = result.index;
    const auto range = index.sectionText(anchor.section);
    if (anchor.before.isEmpty() && anchor.after.isEmpty()) {
        if (anchor.section > index.spinePages.size()) return 0;
        const int first = index.spinePages[anchor.section-1];
        const int count = index.spinePages.value(anchor.section,result.total+1)-first;
        if (anchor.singleImage)
            return range.isEmpty() ? platePage(worker,result,first,count,stop) : 0;
        return first + std::min(count-1,qRound(anchor.vertical*count/100));
    }
    const int pos = anchor.resolve(range);
    if (pos < 0 || range.isEmpty()) return 0;
    const int cursor = int(range.data()-index.text.constData()) + std::min(pos,int(range.size())-1);
    const int page = index.pageFor(cursor);
    result.cursor = index.location(page,cursor-index.starts[page-1]);
    return page;
}

Batch render(ReaderRenderer &worker, const QString &path, QList<int> requested,
             const std::atomic_bool &stop, QList<ReadingPosition> positions, PageLayout layout,
             QSize singlePage, bool initial, QPromise<Batch> &updates)
{
    Batch result;
    if (requested.isEmpty()) {
        Publication book;
        const bool epub = path.endsWith(".epub",Qt::CaseInsensitive);
        if (epub) {
            book = readEpub(path,false,true);
            result.title = book.title;
            result.author = book.author;
            result.rtl = book.rightToLeft;
            result.fixed = book.fixedLayout;
            result.single = book.singlePages;
            if (initial) {
                result.embeddedProgress = !book.locator.isEmpty() || book.legacyProgress;
                includeEpubPositions(positions,path,book);
            }
        }
        // Spine restrictions are known only after reading the package.
        // Pick the matching viewport before asking the renderer for any pixels.
        if (initial && result.single) layout.size = singlePage;
        if (result.fixed) layout = {.fixed = true};
        result.layout = layout;
        const auto show = [&](int page, const ReaderRenderer::Pages &pages) {
            result.pages = pages;
            // The direction and spread restrictions of an opening book
            // must agree with the visible geometry before revealing it.
            if (!stop && !(initial && (result.single || result.rtl || result.fixed))) {
                Batch visible;
                visible.preview = true;
                visible.resume = page;
                visible.pages = result.pages;
                updates.addResult(std::move(visible));
            }
        };
        // The fast preview may use a cached offset only for the same chapter.
        const auto primary = positions.value(0);
        bool compatible = true;
        TextAnchor anchor;
        if (primary.locator.startsWith("epubcfi("))
            anchor = savedAnchor(path,book,primary,compatible);
        QString preview = primary.locator;
        if (compatible && anchor.section && primary.fallback.section(':',1,1).toInt() == anchor.section)
            preview = primary.fallback;
        result.index = worker.open(path,layout,book.spine,stop,preview,show);
        if (stop) return {};
        result.total = result.index.pages.size();
        if (result.total > 0) {
            result.resume = 0;
            for (int i = 0; i < positions.size() && !stop; ++i) {
                const auto &saved = positions[i];
                const bool portable = saved.locator.startsWith("epubcfi(");
                if (portable) {
                    if (i) anchor = savedAnchor(path,book,saved,compatible);
                    result.resume = resolveAnchor(anchor,worker,result,stop);
                    // Bookmarks and notes keep the original cursor as their
                    // key. A different fallback page after reflow alone must
                    // not give the same passage a different identity.
                    if (result.resume && !result.cursor.isEmpty() && compatible
                        && result.cursor.section(':',0,4) == saved.fallback.section(':',0,4)
                        && result.cursor.section(':',6) == saved.fallback.section(':',6))
                        result.cursor = saved.fallback;
                    if (!result.resume && compatible && !saved.fallback.isEmpty()
                        && saved.fallback.section(':',1,1).toInt() == anchor.section)
                        result.resume = result.index.pageAt(saved.fallback,&result.cursor,true);
                } else {
                    result.resume = result.index.pageAt(saved.locator,&result.cursor,initial && epub);
                }
                if (result.resume > 0 && result.resume <= result.total) {
                    if (i) result.warning = "The latest position could not be verified. An earlier saved position is shown.";
                    else if (initial && epub && saved.source == "library" && saved.locator.startsWith("text-v"))
                        result.upgrade = saved;
                    break;
                }
                result.resume = 0;
                result.cursor.clear();
            }
            if (stop) return {};
            if (!result.resume && !positions.isEmpty())
                result.warning = "The saved position could not be verified. The book is open at the beginning.";
            result.resume = std::clamp(result.resume,1,result.total);
            const int start = result.resume - (result.resume-1)%2;
            if (result.pages.contains(start) && (start == result.total || result.pages.contains(start+1))) {
                result.pages.remove(result.total+1);
                return result;
            }
            requested << start;
            if (start < result.total) requested << start+1;
        }
        result.pages.clear();
    }
    if (!requested.isEmpty()) {
        // Yield to the scheduler after each pair, so a new jump can
        // supersede speculative work.
        result.pages = worker.paint(requested.mid(0,2),layout,stop);
    }
    if (result.pages.isEmpty() && !stop)
        result.error = "This edition could not be rendered. Try Open in… from the book menu.";
    return result;
}
}

ReaderDocument::~ReaderDocument()
{
    flushProgress();
    *stopped = true;
    searchStop.request_stop();
    if (worker) worker->thread()->quit();
}

void ReaderDocument::flushProgress()
{
    if (!pendingExport) return;
    statePool()->start([task = std::exchange(pendingExport,{})] {
        try { task(); }
        catch (const std::exception &error) { qWarning("EPUB position stayed local: %s",error.what()); }
    });
}

void ReaderDocument::open(const QString &source, const QString &id,
                          const QString &libraryRoot, const QString &expectedId)
{
    if (!path.isEmpty() || !QFileInfo(source).isAbsolute()) return;
    path = source;
    fileId = id;
    root = libraryRoot;
    libraryId = expectedId;
    connect(qApp,&QCoreApplication::aboutToQuit,this,&ReaderDocument::flushProgress);
    prepare();
}

bool ReaderDocument::ready(int page, int columns) const
{
    return page > 0 && page <= total && pages.contains(page) &&
           (columns == 1 || page == total || pages.contains(page + 1));
}

void ReaderDocument::choose(const QUrl &url)
{
    if (!url.isLocalFile()) return;
    if (path.isEmpty()) return emit chosen(url.toLocalFile());
    const auto app = QCoreApplication::applicationFilePath();
    QThreadPool::globalInstance()->start([app,url] {
        QProcess::startDetached(app,{"--reader",url.toLocalFile()});
    });
}

void ReaderDocument::search(const QString &term)
{
    searchStop.request_stop();
    searchStop = std::stop_source{};
    const auto token = searchStop.get_token();
    if (term.trimmed().isEmpty()) return emit found({});
    auto *watcher = new QFutureWatcher<QVariantList>(this);
    connect(watcher,&QFutureWatcher<QVariantList>::finished,this,[this,watcher,token] {
        watcher->deleteLater();
        if (!token.stop_requested()) emit found(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([index=index,term,token] { return index.search(term,token); }));
}

void ReaderDocument::repaginate(QSize page, QSize singlePage, int font, qreal pixelsPerUnit)
{
    if (fixed) return;
    openingSingle = singlePage.expandedTo(QSize(300,300));
    const PageLayout target{page.expandedTo(QSize(300,300)),std::clamp(font,13,31),pixelsPerUnit};
    if (target == wanted) return;
    wanted = target;
    if (path.isEmpty()) return;
    if (working) *stopped = true;
    if (wanted == previous.layout && !previous.index.pages.isEmpty()) {
        const int page = previous.index.pageAt(cursor);
        const int first = page - (page-1)%2;
        // If the reader moved meanwhile, reuse the index and fetch just
        // the missing pair. Keep the old spread visible until it arrives.
        if (previous.pages.contains(first) &&
            (first == previous.index.pages.size() || previous.pages.contains(first+1))) {
            std::swap(layout,previous.layout);
            std::swap(index,previous.index);
            const int visible = current - (current-1)%2;
            std::swap(pages,previous.pages);
            previous.pages.removeIf([visible](auto it) {
                return it.key() != visible && it.key() != visible+1;
            });
            total = index.pages.size();
            current = page;
            if (pending) pending = std::clamp(index.pageAt(pendingLocation),1,total);
            searchStop.request_stop();
            emit indexChanged();
        }
    }
    if (total && wanted == layout) preview = {};
    emit pagesChanged();
    prepare();
}

QVariantList ReaderDocument::marks() const
{
    auto list = annotations;
    for (auto &row : list) {
        auto mark = row.toMap();
        mark["page"] = index.pageAt(mark["location"].toString());
        row = mark;
    }
    return list;
}

void ReaderDocument::mark(int page, const QString &kind, const QString &body, const QString &existing)
{
    if (page < 1 || page > total || !available()) return;
    const auto key = !existing.isEmpty() ? existing : page == current ? cursor : index.location(page);
    const bool remove = body.isEmpty();
    annotations.removeIf([&](const QVariant &row) {
        auto item = row.toMap();
        return item["location"] == key && item["kind"] == kind;
    });
    if (!remove) annotations << QVariantMap{{"location",key},{"kind",kind},{"label",body}};
    emit indexChanged();
    if (!localState.isEmpty())
        return write([file=localState,list=annotations] { saveMarks(file,list); });
    write([root=root,libraryId=libraryId,id=fileId,key,kind,body,remove] {
        Catalog(root,Catalog::Access::Desktop,libraryId).setReaderMark(id,key,kind,body,remove);
    });
}

void ReaderDocument::jump(int page, const QString &location)
{
    if (page < 1 || page > total || previewing()) return;
    if (!warning.isEmpty()) return;
    pending = page;
    pendingLocation = location.isEmpty() ? index.location(page) : location;
    emit pagesChanged();
    prepare();
}

void ReaderDocument::settle(int page)
{
    if (!warning.isEmpty() || !ready(page,1)) return;
    current = page;
    cursor = pendingLocation.isEmpty() ? index.location(current) : std::exchange(pendingLocation,{});
    const auto timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const auto point = passage(index,cursor,current);
    if (embeddedProgress && !localState.isEmpty()) {
        pendingExport = {};
        if (point.section > 0)
            pendingExport = [path=path,state=localState,point,timestamp] {
                saveEmbedded(path,state,point,timestamp);
            };
    }
    write([root=root,libraryId=libraryId,id=fileId,location=cursor,file=localState,timestamp,point,path=path] {
        ReadingPosition saved{location,timestamp};
        if (point.section > 0) {
            try { saved = portablePosition(path,point,location,timestamp); }
            catch (const std::exception &e) { qWarning("Saved a local cursor: %s",e.what()); }
        }
        if (!file.isEmpty()) {
            QSettings settings(file,QSettings::IniFormat);
            settings.setValue("location",saved.locator);
            settings.setValue("timestamp",saved.timestamp);
            settings.setValue("fallback",saved.fallback);
            settings.setValue("spinePath",saved.spinePath);
            settings.setValue("sectionHash",saved.sectionHash);
            settings.setValue("quoteBefore",saved.quoteBefore);
            settings.setValue("quoteAfter",saved.quoteAfter);
            settings.sync();
            if (settings.status() != QSettings::NoError) throw std::runtime_error("Could not save reader data.");
            return;
        }
        Catalog(root,Catalog::Access::Desktop,libraryId).saveLocation(id,saved);
    });
    emit pagesChanged();
    prepare();
}

void ReaderDocument::write(std::function<void()> task)
{
    // Serialize writes in reading order, independent of render batches. The
    // process drains its state queue on exit, including an immediate close.
    auto *save = new QFutureWatcher<QString>(this);
    connect(save,&QFutureWatcher<QString>::finished,this,[this,save] {
        const auto error = save->result();
        save->deleteLater();
        if (!error.isEmpty()) {
            failure = "Could not save the reading position. " + error;
            emit pagesChanged();
        }
    });
    save->setFuture(QtConcurrent::run(statePool(),[task = std::move(task)] {
        try {
            task();
            return QString{};
        } catch (const std::exception &e) {
            return QString::fromUtf8(e.what());
        }
    }));
}

void ReaderDocument::prepare()
{
    if (working || !failure.isEmpty()) return;
    QList<int> request;
    const auto format = wanted;
    const bool initial = !total;
    if (total && !reflowing()) {
        const int target = pending ? pending : current;
        const int start = target - (target - 1) % 2;
        if (pending && ready(start,2)) {
            const int jump = std::exchange(pending,0);
            settle(jump);
            return;
        }
        const int visible = current - (current-1)%2;
        for (auto it = pages.begin(); it != pages.end();) {
            if ((it.key() < start - 2 || it.key() > start + 5) &&
                it.key() != visible && it.key() != visible+1) it = pages.erase(it);
            else ++it;
        }
        for (int delta : {0,1,2,3,-2,-1,4,5}) {
            const int number = start + delta;
            if (number >= 1 && number <= total && !pages.contains(number)) request << number;
            if (request.size() == (pending ? 2 : 4)) break;
        }
        if (request.isEmpty()) return;
    }
    ReadingIndex reuse;
    if (reflowing()) {
        if (wanted.sameFlow(layout)) reuse = index;
        else if (wanted.sameFlow(previous.layout)) reuse = previous.index;
    }
    if (!reuse.pages.isEmpty()) {
        const int target = std::clamp(reuse.pageAt(cursor),1,int(reuse.pages.size()));
        const int first = target - (target-1)%2;
        request << first;
        if (first < reuse.pages.size()) request << first+1;
    }
    working = true;
    stopped = std::make_shared<std::atomic_bool>(false);
    auto *job = new QFutureWatcher<Batch>(this);
    connect(job,&QFutureWatcher<Batch>::resultReadyAt,this,[this,job](int i) {
        if (*stopped) return;
        const auto batch = job->resultAt(i);
        if (batch.preview) {
            preview = {batch.resume,batch.pages};
            emit pagesChanged();
        }
    });
    connect(job,&QFutureWatcher<Batch>::finished,this,[this,job,format,initial] {
        job->deleteLater();
        working = false;
        if (*stopped || format != wanted) return prepare();
        preview = {};
        const auto batch = job->resultAt(job->future().resultCount()-1);
        if (!batch.error.isEmpty()) failure = batch.error;
        if (failure.isEmpty()) {
            if (batch.total) {
                if (!initial) {
                    const int first = current - (current-1)%2;
                    previous = {layout,std::move(index),{}};
                    for (int page : {first,first+1})
                        if (pages.contains(page)) previous.pages.insert(page,pages.value(page));
                }
                pages.clear();
                if (initial) wanted = batch.layout;
                layout = wanted;
                index = batch.index;
                searchStop.request_stop();
                if (initial) {
                    annotations = batch.marks;
                    localState = batch.localState;
                    embeddedProgress = batch.embeddedProgress;
                    warning = batch.warning;
                    if (!batch.managed.root.isEmpty()) {
                        root = batch.managed.root;
                        libraryId = batch.managed.libraryId;
                        fileId = batch.managed.fileId;
                    }
                    bookTitle = batch.title;
                    bookAuthor = batch.author;
                    rtl = batch.rtl;
                    single = batch.single;
                    fixed = batch.fixed;
                }
                if (!batch.upgrade.locator.isEmpty() && !batch.managed.root.isEmpty()) {
                    // Conversion is opportunistic. A failed conversion cannot stop
                    // reading, advance the clock or overwrite a concurrent save.
                    auto location = batch.cursor;
                    if (location.startsWith("text-v1:"))
                        location = batch.index.location(batch.resume,location.section(':',1,1).toInt()-batch.index.starts[batch.resume-1]);
                    const auto point = passage(batch.index,location,batch.resume);
                    if (point.section) {
                        statePool()->start([managed=batch.managed,path=path,point,location,old=batch.upgrade] {
                            try {
                                const auto saved = portablePosition(path,point,location,old.timestamp);
                                if (!saved.fallback.isEmpty())
                                    Catalog(managed.root,Catalog::Access::Desktop,managed.libraryId)
                                        .upgradeLocation(managed.fileId,old,saved);
                            } catch (const std::exception &e) {
                                qWarning("Kept the original reading position: %s",e.what());
                            }
                        });
                    }
                }
                total = batch.total;
                current = std::clamp(batch.resume,1,total);
                cursor = batch.cursor.isEmpty() ? index.location(current) : batch.cursor;
                if (pending) pending = std::clamp(index.pageAt(pendingLocation),1,total);
                emit indexChanged();
            }
            pages.insert(batch.pages);
        }
        emit pagesChanged();
        if (!announced && available() && failure.isEmpty()) {
            announced = true;
            emit opened();
        }
        prepare();
    });
    if (!worker) worker = ReaderRenderer::create();
    QPromise<Batch> promise;
    job->setFuture(promise.future());
    QMetaObject::invokeMethod(worker,[worker = worker,updates = std::move(promise),
                                      path = path,request,stop = stopped,root = root,
                                      libraryId = libraryId,id = fileId,format,initial,cursor = cursor,reuse,singlePage = openingSingle]() mutable {
        updates.start();
        const auto finish = qScopeGuard([&] { updates.finish(); });
        if (*stop) return;
        try {
            QList<ReadingPosition> positions;
            if (!cursor.isEmpty()) positions.append(ReadingPosition{cursor,{}});
            QVariantList marks;
            QString local;
            ManagedFile managed{root,libraryId,id};
            if (initial && root.isEmpty()) managed = recognizeManagedFile(path);
            if (initial && managed.root.isEmpty()) {
                const auto ext = QFileInfo(path).suffix().toLower();
                if (ext != "epub" && ext != "fb2" && ext != "mobi" && ext != "prc")
                    throw std::runtime_error("Choose an EPUB, FB2 or MOBI book.");
                local = looseState(path,QFileInfo(QSettings().fileName()).absolutePath()+"/reader",*stop);
                if (*stop) return;
                QSettings settings(local,QSettings::IniFormat);
                const auto locator = settings.value("location").toString();
                if (!locator.isEmpty())
                    positions.append(ReadingPosition{locator,settings.value("timestamp").toString(),
                        settings.value("fallback").toString(),settings.value("spinePath").toString(),
                        settings.value("sectionHash").toByteArray(),"local",
                        settings.value("quoteBefore").toString(),settings.value("quoteAfter").toString()});
                marks = settings.value("marks").toList();
            } else if (initial) {
                Catalog db(managed.root,Catalog::Access::ReadOnly,managed.libraryId);
                const auto expected = db.filePath(managed.fileId);
                if (expected.isEmpty() || expected != (root.isEmpty() ? QFileInfo(path).canonicalFilePath() : path))
                    throw std::runtime_error("The book has moved or been replaced.");
                positions = db.readingPositions(managed.fileId);
                marks = db.readerMarks(managed.fileId);
            }
            auto batch = *stop ? Batch{} : render(*worker,path,request,*stop,std::move(positions),format,singlePage,initial,updates);
            if (!reuse.pages.isEmpty()) {
                batch.index = reuse;
                batch.total = reuse.pages.size();
                batch.resume = reuse.pageAt(cursor);
                batch.cursor = cursor;
            }
            batch.marks = marks;
            batch.localState = local;
            batch.managed = managed;
            updates.addResult(std::move(batch));
        } catch (const std::exception &e) {
            if (*stop) return;
            Batch batch;
            batch.error = QString::fromUtf8(e.what());
            updates.addResult(std::move(batch));
        }
    },Qt::QueuedConnection);
}

void ReaderLeaf::setDocument(ReaderDocument *value)
{
    if (book == value) return;
    if (book) disconnect(book,nullptr,this,nullptr);
    book = value;
    if (book) connect(book,&ReaderDocument::pagesChanged,this,&ReaderLeaf::refresh);
    refresh();
    emit documentChanged();
}

void ReaderLeaf::setNumber(int value)
{
    if (value == page) return;
    page = value;
    refresh();
    emit numberChanged();
}

void ReaderLeaf::refresh()
{
    const QImage next = book ? book->image(page) : QImage{};
    if (sheet.cacheKey() == next.cacheKey()) return;
    sheet = next;
    dirty = true;
    update();
}

QSGNode *ReaderLeaf::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    auto *node = static_cast<QSGSimpleTextureNode *>(old);
    if (sheet.isNull() || dirty) {
        delete node;
        node = nullptr;
        dirty = false;
    }
    if (sheet.isNull()) return nullptr;
    if (!node) {
        auto *texture = window()->createTextureFromImage(sheet);
        if (!texture) return nullptr;
        node = new QSGSimpleTextureNode;
        node->setTexture(texture);
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
    }
    // The two axes can differ by a fraction of a logical pixel when the
    // enclosing spread is rounded to physical pixels. Don't letterbox that
    // fraction back into the text. Still fit old pages while resizing.
    auto size = QSizeF(sheet.size()).scaled(boundingRect().size(),Qt::KeepAspectRatio);
    if (width()-size.width() < 1 && height()-size.height() < 1)
        size = boundingRect().size();
    node->setRect(QRectF((width()-size.width())/2,(height()-size.height())/2,size.width(),size.height()));
    return node;
}
