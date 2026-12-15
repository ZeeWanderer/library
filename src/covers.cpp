#include "covers.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QQuickTextureFactory>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <atomic>

import library.epub;

class CoverResponse final : public QQuickImageResponse {
public:
    // Qt keeps even cancelled responses alive until finished().
    void cancel() override { cancelled = true; }
    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(image);
    }
    void deliver(const QImage &result)
    {
        image = result;
        emit finished();
    }
    std::atomic_bool cancelled = false;
private:
    QImage image;
};

namespace {
QImage missing()
{
    QImage image(1, 1, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    return image;
}

QImage decode(const QString &source, QSize box)
{
    if (source.isEmpty() || QFileInfo(source).canonicalFilePath() != source)
        return {};
    QByteArray data;
    QBuffer buffer(&data);
    QImageReader reader;
    if (source.endsWith(".epub")) {
        try {
            data = readEpub(source, true).cover;
        } catch (const std::exception &) {
            return {};
        }
        if (data.isEmpty())
            return {};
        buffer.open(QIODevice::ReadOnly);
        reader.setDevice(&buffer);
    } else {
        reader.setFileName(source);
    }
    reader.setAutoTransform(true);
    const QSize native = reader.size();
    if (native.isEmpty() || qint64(native.width()) * native.height() > 64000000)
        return {};
    if (reader.transformation().testFlag(QImageIOHandler::TransformationRotate90))
        box.transpose();
    reader.setScaledSize(native.scaled(box, Qt::KeepAspectRatio));
    return reader.read();
}

// Only touch our own versioned previews. A missing, read-only or redirected
// cache must never prevent loading a book or redirect writes out of the library.
bool safeDirectory(const QString &path, bool create)
{
    const auto root = QFileInfo(path).dir().absolutePath();
    for (const auto &part : {root, path}) {
        const QFileInfo info(part);
        if (info.isSymLink())
            return false;
        if (!info.exists() && create)
            QDir().mkdir(part);
        if (QDir(part).canonicalPath() != part)
            return false;
    }
    return true;
}

void trim(const QString &path)
{
    if (!safeDirectory(path, false))
        return;
    // Include the old width-only thumbnails in the same eviction budget.
    static const QRegularExpression pattern("^[a-f0-9]{64}-[0-9]{1,3}(?:x[0-9]{1,3})?\\.png$");
    qint64 bytes = 0;
    const auto entries = QDir(path).entryInfoList({"*.png"}, QDir::Files | QDir::NoSymLinks, QDir::Time);
    for (const auto &file : entries) {
        if (!pattern.match(file.fileName()).hasMatch())
            continue;
        bytes += file.size();
        if (bytes > 256 * 1024 * 1024)
            QFile::remove(file.absoluteFilePath());
    }
}

QImage preview(const QString &directory, const QString &key, const QSize &box)
{
    if (!safeDirectory(directory, false))
        return {};
    const QFileInfo file(directory + '/' + key + ".png");
    if (file.isSymLink() || !file.isFile() || file.size() > 3 * 1024 * 1024)
        return {};
    QFile bytes(file.filePath());
    if (!bytes.open(QIODevice::ReadOnly) || bytes.peek(8) != QByteArrayLiteral("\x89PNG\r\n\x1a\n"))
        return {};
    QImageReader reader(&bytes, "png");
    reader.setAutoDetectImageFormat(false);
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > box.width() || size.height() > box.height())
        return {};
    return reader.read();
}
}

Covers::Covers()
{
    readers.setMaxThreadCount(3);
    writer.setMaxThreadCount(1);
}

Covers::~Covers()
{
    waitForDone();
}

void Covers::waitForDone()
{
    readers.waitForDone();
    writer.waitForDone();
}

Covers::Stats Covers::stats() const
{
    QMutexLocker lock(&mutex);
    auto result = counters;
    result.bytes = images.totalCost();
    return result;
}

void Covers::setBooks(const QString &folder, const QList<Book> &books)
{
    QHash<QString,QString> paths;
    for (const auto &book : books) {
        if (!book.coverKey.isEmpty())
            paths.insert(book.coverKey, book.coverPath.isEmpty() ? book.path : book.coverPath);
        if (book.customCover && !book.originalCoverKey.isEmpty())
            paths.insert(book.originalCoverKey,book.originalCoverPath.isEmpty() ? book.path : book.originalCoverPath);
    }
    QMutexLocker lock(&mutex);
    sources.swap(paths);
    ahead.clear();
    const QString base = QDir(folder).canonicalPath();
    const QString next = base.isEmpty() ? QString{} : base + "/cache/covers-v1";
    if (directory != next) {
        directory = next;
        if (!next.isEmpty())
            writer.start([next] { trim(next); });
    }
}

QQuickImageResponse *Covers::requestImageResponse(const QString &id, const QSize &)
{
    auto *response = new CoverResponse;
    QMutexLocker lock(&mutex);
    submit(id, response);
    return response;
}

void Covers::anticipate(const QStringList &keys, QSize box)
{
    QMutexLocker lock(&mutex);
    ahead.clear();
    for (const auto &source : keys) {
        if (!sources.contains(source))
            continue;
        const QString key = source + '-' + QString::number(box.width()) + 'x' + QString::number(box.height());
        ahead.insert(key);
        submit(key, nullptr);
    }
}

// Called with mutex held. A visible request promotes queued speculation.
// One worker claims each key, the others exit without touching the source.
void Covers::submit(const QString &key, CoverResponse *response)
{
    if (auto *image = images.object(key)) {
        if (response) {
            ++counters.memory;
            readers.start([response, result = *image] { response->deliver(result); }, 2);
        }
        return;
    }
    const bool fresh = !pending.contains(key);
    auto &request = pending[key];
    const bool promote = response && request.clients.isEmpty() && !request.running;
    if (response)
        request.clients.append(response);
    if (fresh || promote)
        readers.start([this,key] { prepare(key); }, response ? 1 : 0);
}

void Covers::prepare(const QString &key)
{
    QMutexLocker lock(&mutex);
    auto it = pending.find(key);
    if (it == pending.end() || it->running)
        return;
    it->running = true;
    const bool wanted = ahead.contains(key) || std::any_of(it->clients.cbegin(), it->clients.cend(),
        [](const auto *client) { return !client->cancelled.load(); });
    if (!wanted) {
        // Retire the abandoned job before unlocking. A visible request arriving
        // as we change direction needs a fresh job, never the cancelled result.
        const auto cancelled = pending.take(key).clients;
        lock.unlock();
        for (auto *response : cancelled)
            response->deliver({});
        return;
    }
    const auto path = sources.value(key.section('-',0,0));
    const auto cache = directory;
    lock.unlock();

    bool disk = false;
    QImage image;
    if (!path.isEmpty()) {
        const auto dimensions = key.section('-',1);
        const QSize box(dimensions.section('x',0,0).toInt(),dimensions.section('x',1).toInt());
        if (!box.isEmpty() && box.width() <= 600 && box.height() <= 820) {
            if (!cache.isEmpty())
                image = preview(cache,key,box);
            disk = !image.isNull();
            if (!disk)
                image = decode(path,box);
        }
    }
    const bool persistable = !disk && !image.isNull();
    if (image.isNull())
        image = missing();
    lock.relock();
    const auto clients = pending.take(key).clients;
    if (cache == directory && !path.isEmpty()) {
        if (disk) ++counters.disk;
        else ++counters.decoded;
        if (clients.isEmpty()) ++counters.warmed;
        images.insert(key, new QImage(image), image.sizeInBytes());
    }
    lock.unlock();
    for (auto *response : clients)
        response->deliver(image);
    // Keep only the key in the write queue, never pin evicted bitmaps.
    if (persistable && !cache.isEmpty())
        writer.start([this,cache,key] { persist(cache,key); });
}

void Covers::persist(const QString &cache, const QString &key)
{
    QMutexLocker lock(&mutex);
    const auto *cached = images.object(key);
    if (!cached || cache != directory)
        return;
    const auto image = *cached;
    lock.unlock();
    if (!safeDirectory(cache, true))
        return;
    const QString path = cache + '/' + key + ".png";
    if (QFileInfo(path).isSymLink())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    QImageWriter encoder(&file,"png");
    encoder.setCompression(10);
    if (!encoder.write(image) || !file.commit())
        return;
    lock.relock();
    const bool sweep = ++counters.written % 32 == 0;
    lock.unlock();
    if (sweep)
        trim(cache);
}
