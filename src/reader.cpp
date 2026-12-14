#include "reader.h"
#include "catalog.h"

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
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>
#include <algorithm>
#include <stdexcept>

import library.epub;

namespace {
// Oversample ordinary leaves. Bound the pair's RGBA transfer and the
// decoded neighborhood on large and very wide displays.
constexpr QSize rasterLimit{1536,2048};

QSize rasterSize(const PageLayout &layout)
{
    return (layout.size*2).boundedTo(rasterLimit);
}

struct ManagedFile { QString root, libraryId, fileId; };

struct Batch {
    QHash<int,QImage> pages;
    int total = 0, resume = 1;
    PageLayout layout;
    bool preview = false;
    bool rtl = false, single = false, fixed = false;
    QString error, cursor, localState, title, author;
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
QString looseState(const QString &path, const std::atomic_bool &stop)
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
    return QFileInfo(QSettings().fileName()).absolutePath()+"/reader/"+digest.result().toHex()+".ini";
}

void saveLoose(const QString &file, const QString &key, const QVariant &value)
{
    QSettings settings(file,QSettings::IniFormat);
    settings.setValue(key,value);
    if (key == "location")
        settings.setValue("timestamp",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    settings.sync();
    if (settings.status() != QSettings::NoError)
        throw std::runtime_error("Could not save local reader data.");
}

QString renderer()
{
    const auto tool = QStandardPaths::findExecutable("mutool");
#ifdef LIBRARY_MUTOOL
    // A KDE launcher need not inherit the development shell's PATH.
    if (tool.isEmpty() && QFileInfo(LIBRARY_MUTOOL).isExecutable()) return LIBRARY_MUTOOL;
#endif
    return tool;
}

// mutool emits a sequence of PNGs to stdout. Walk chunk lengths rather than
// looking for byte patterns that can occur inside compressed illustrations.
QImage takePage(QByteArrayView &data)
{
    if (!data.startsWith("\x89PNG\r\n\x1a\n")) return {};
    qsizetype pos = 8;
    while (data.size() - pos >= 12) {
        const auto length = qFromBigEndian<quint32>(data.data() + pos);
        if (length > data.size() - pos - 12) return {};
        const auto type = data.sliced(pos + 4,4);
        pos += 12 + length;
        if (type == "IEND") {
            const auto result = QImage::fromData(data.first(pos),"PNG");
            data = data.sliced(pos);
            return result;
        }
    }
    return {};
}

// The interactive renderer sends uncompressed RGBA. Compressing the
// visible pair as PNG before decoding it again costs more than painting it.
QImage takePixmap(QByteArrayView &data)
{
    const auto end = data.first(std::min<qsizetype>(data.size(),256)).indexOf("ENDHDR\n");
    if (end < 0) return {};
    const auto header = data.first(end).toByteArray().split('\n');
    if (header.size() < 6 || header[0] != "P7" || !header[1].startsWith("WIDTH ") ||
        !header[2].startsWith("HEIGHT ") || header[3] != "DEPTH 4" ||
        header[4] != "MAXVAL 255" || header[5] != "TUPLTYPE RGB_ALPHA") return {};
    const int width = header[1].mid(6).toInt();
    const int height = header[2].mid(7).toInt();
    if (width <= 0 || height <= 0 || width > rasterLimit.width()+2 ||
        height > rasterLimit.height()+2) return {};
    data = data.sliced(end+7);
    const int bytes = width*height*4;
    if (data.size() < bytes) return {};
    QImage image(reinterpret_cast<const uchar *>(data.data()),width,height,width*4,QImage::Format_RGBA8888);
    data = data.sliced(bytes);
    return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

void prefer(Catalog::Position &saved, const Publication &book)
{
    const auto observed = QDateTime::fromString(saved.timestamp,Qt::ISODateWithMs);
    if (!book.locator.isEmpty() && (!observed.isValid() ||
        QDateTime::fromString(book.timestamp,Qt::ISODateWithMs) > observed))
        saved = {book.locator,book.timestamp};
}

// Calibre names the standalone viewer record after the exact absolute path.
// Read only this edition on open. Never scan the viewer profile or write it.
void checkViewer(const QString &path, Catalog::Position &saved)
{
    const auto key = QCryptographicHash::hash(path.toUtf8(),QCryptographicHash::Sha256).toHex();
    const QStringList roots{QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation),
        QDir::homePath()+"/.var/app/com.calibre_ebook.calibre/config"};
    for (const auto &root : roots) {
        QFile f(root+"/calibre/viewer/annots/"+key+".json");
        const QFileInfo info(f);
        if (info.isFile() && !info.isSymLink() && info.size() <= 8*1024*1024 && f.open(QIODevice::ReadOnly))
            prefer(saved,calibreAnnotations(f.read(8*1024*1024)));
    }
}

Batch render(const QString &path, QList<int> requested, const std::atomic_bool &stop,
             Catalog::Position saved, PageLayout layout, QSize singlePage, bool initial, QPromise<Batch> &updates)
{
    Batch result;
    const auto tool = renderer();
    if (tool.isEmpty()) {
        result.error = "Install MuPDF’s mutool or choose Open in… for an external reader.";
        return result;
    }
    const bool opening = requested.isEmpty();
    if (opening) {
        TextAnchor anchor;
        QStringList spine;
        if (path.endsWith(".epub",Qt::CaseInsensitive)) {
            const auto book = readEpub(path,false,true);
            spine = book.spine;
            result.title = book.title;
            result.author = book.author;
            result.rtl = book.rightToLeft;
            result.fixed = book.fixedLayout;
            result.single = book.singlePages;
            if (initial) {
                prefer(saved,book);
                checkViewer(path,saved);
                if (saved.locator.startsWith("epubcfi(")) anchor = epubAnchor(path,book,saved.locator);
            }
        }
        // Spine restrictions are known only after reading the package.
        // Pick the matching viewport before asking the renderer for any pixels.
        if (initial && result.single) layout.size = singlePage;
        if (result.fixed) layout = {};
        result.layout = layout;
        const auto select = [&](const ReadingIndex &index) {
            result.total = index.pages.size();
            result.resume = index.pageAt(saved.locator);
            if (result.resume > 0 && (saved.locator.startsWith("text-v1:") || saved.locator.startsWith("text-v2:")))
                result.cursor = saved.locator;
            const QString needle = anchor.before + anchor.after;
            const auto range = index.sectionText(anchor.section);
            const auto pos = range.indexOf(needle);
            if (needle.size() >= 24 && pos >= 0 && range.indexOf(needle,pos+1) < 0) {
                const auto base = range.data() - index.text.constData();
                const int cursor = int(base + pos + anchor.before.size()) - int(anchor.after.isEmpty());
                result.resume = index.pageFor(cursor);
                result.cursor = index.location(result.resume,cursor-index.starts[result.resume-1]);
            }
            result.resume = std::clamp(result.resume,1,int(index.pages.size()));
            return result.resume;
        };
        const auto show = [&](QByteArrayView data, int page, bool early) {
            const int first = page - (page-1)%2;
            for (int number : {first,first+1}) {
                if (!early && number > result.total) break;
                const auto image = takePixmap(data);
                if (image.isNull()) {
                    result.pages.clear();
                    return;
                }
                result.pages.insert(number,image);
            }
            result.resume = page;
            // The direction and spread restrictions of an opening book
            // must agree with the visible geometry before revealing it.
            if (early && !stop && !(initial && (result.single || result.rtl || result.fixed))) {
                Batch visible;
                visible.preview = true;
                visible.resume = page;
                visible.pages = result.pages;
                updates.addResult(std::move(visible));
            }
        };
        result.index = ReadingIndex::build(tool,path,layout,spine,stop,saved.locator,rasterSize(layout),select,show);
        if (stop) return {};
        result.total = result.index.pages.size();
        if (result.total > 0) {
            const int page = select(result.index);
            const int start = page - (page-1)%2;
            if (result.pages.contains(start)) {
                result.pages.remove(result.total+1);
                return result;
            }
            result.pages.clear();
            // Older mutool builds may lack the scripting PAM encoder.
            requested << start;
            if (start < result.total) requested << start+1;
        }
    }
    QStringList range;
    for (int number : requested) range << QString::number(number);
    QByteArray output, diagnostics;
    result.error = "This edition could not be rendered. Try Open in… from the book menu.";
    const bool fallback = requested.isEmpty();
    const QStringList args{"draw","-a","-N","-W",QString::number(layout.size.width()),
        "-H",QString::number(layout.size.height()),"-S",QString::number(layout.font),
        "-o","-","-F","png","-c","rgba","-w",QString::number(rasterSize(layout).width()),
        "-h",QString::number(rasterSize(layout).height()),path,
        fallback ? QString("1,2,N") : range.join(',')};
    if (!runMuPDF(tool,args,stop,output,diagnostics)) return result;

    // Require a page report for every raster. Never silently accept a
    // clamped page number if the source was replaced between batches.
    const auto prefix = "page " + QFile::encodeName(path) + " ";
    QList<int> numbers;
    for (const auto &line : diagnostics.split('\n')) {
        if (line.startsWith(prefix)) numbers << line.mid(prefix.size()).trimmed().toInt();
    }
    if (fallback) {
        if (numbers.size() != 3 || numbers[0] != 1 || numbers[2] < 1 ||
            numbers[1] != std::min(2,numbers[2])) return result;
        result.total = numbers.last();
        if (result.total > 100000) return result;
        result.index.pages.resize(result.total);
        result.index.starts.resize(result.total);
        result.resume = std::clamp(result.index.pageAt(saved.locator),1,result.total);
    } else if (numbers != requested) return result;
    QByteArrayView data(output);
    for (int n : numbers) {
        auto page = takePage(data);
        if (page.isNull()) return result;
        result.pages.insert(n,page.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
    }
    result.error.clear();
    return result;
}
}

ReaderDocument::~ReaderDocument()
{
    *stopped = true;
}

void ReaderDocument::open(const QString &source, const QString &id,
                          const QString &libraryRoot, const QString &expectedId)
{
    if (!path.isEmpty() || !QFileInfo(source).isAbsolute()) return;
    path = source;
    fileId = id;
    root = libraryRoot;
    libraryId = expectedId;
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
    const auto serial = ++searchSerial;
    if (term.trimmed().isEmpty()) return emit found({});
    auto *watcher = new QFutureWatcher<QVariantList>(this);
    connect(watcher,&QFutureWatcher<QVariantList>::finished,this,[this,watcher,serial] {
        watcher->deleteLater();
        if (serial == searchSerial) emit found(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([index=index,term] { return index.search(term); }));
}

void ReaderDocument::repaginate(QSize page, QSize singlePage, int font)
{
    if (fixed) return;
    openingSingle = singlePage.expandedTo(QSize(300,300));
    const PageLayout target{page.expandedTo(QSize(300,300)),std::clamp(font,13,31)};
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
            ++searchSerial;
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
        return write([file=localState,list=annotations] { saveLoose(file,"marks",list); });
    write([root=root,libraryId=libraryId,id=fileId,key,kind,body,remove] {
        Catalog(root,Catalog::Access::Desktop,libraryId).setReaderMark(id,key,kind,body,remove);
    });
}

void ReaderDocument::jump(int page, const QString &location)
{
    if (page < 1 || page > total || previewing()) return;
    pending = page;
    pendingLocation = location.isEmpty() ? index.location(page) : location;
    emit pagesChanged();
    prepare();
}

void ReaderDocument::settle(int page)
{
    if (!ready(page,1)) return;
    current = page;
    cursor = pendingLocation.isEmpty() ? index.location(current) : std::exchange(pendingLocation,{});
    write([root=root,libraryId=libraryId,id=fileId,location=cursor,file=localState] {
        if (!file.isEmpty()) return saveLoose(file,"location",location);
        Catalog(root,Catalog::Access::Desktop,libraryId).saveLocation(id,location);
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
    if (reflowing() && wanted == previous.layout && !previous.index.pages.isEmpty()) {
        reuse = previous.index;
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
                ++searchSerial;
                if (initial) {
                    annotations = batch.marks;
                    localState = batch.localState;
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
    job->setFuture(QtConcurrent::run([path = path,request,stop = stopped,root = root,
                                      libraryId = libraryId,id = fileId,format,initial,cursor = cursor,reuse,singlePage = openingSingle](QPromise<Batch> &updates) {
        try {
            Catalog::Position saved{cursor,{}};
            QVariantList marks;
            QString local;
            ManagedFile managed{root,libraryId,id};
            if (initial && root.isEmpty()) managed = recognizeManagedFile(path);
            if (initial && managed.root.isEmpty()) {
                const auto ext = QFileInfo(path).suffix().toLower();
                if (ext != "epub" && ext != "fb2" && ext != "mobi" && ext != "prc")
                    throw std::runtime_error("Choose an EPUB, FB2 or MOBI book.");
                local = looseState(path,*stop);
                if (*stop) return;
                QSettings settings(local,QSettings::IniFormat);
                saved = {settings.value("location").toString(),settings.value("timestamp").toString()};
                marks = settings.value("marks").toList();
            } else if (initial) {
                Catalog db(managed.root,Catalog::Access::ReadOnly,managed.libraryId);
                const auto expected = db.filePath(managed.fileId);
                if (expected.isEmpty() || expected != (root.isEmpty() ? QFileInfo(path).canonicalFilePath() : path))
                    throw std::runtime_error("The book has moved or been replaced.");
                saved = db.readingPosition(managed.fileId);
                marks = db.readerMarks(managed.fileId);
            }
            auto batch = *stop ? Batch{} : render(path,request,*stop,saved,format,singlePage,initial,updates);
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
            Batch batch;
            batch.error = QString::fromUtf8(e.what());
            updates.addResult(std::move(batch));
        }
    }));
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
    const auto size = QSizeF(sheet.size()).scaled(boundingRect().size(),Qt::KeepAspectRatio);
    node->setRect(QRectF((width()-size.width())/2,(height()-size.height())/2,size.width(),size.height()));
    return node;
}
