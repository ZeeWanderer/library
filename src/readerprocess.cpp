module;

#include "readerwire.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QProcess>
#include <QScopeGuard>
#include <QtEndian>
#include <atomic>
#include <stdexcept>

module library.rendering;

namespace {
void require(bool ok)
{
    if (!ok) throw std::runtime_error("The rendering worker could not read this edition.");
}

struct ResponseLimit : std::runtime_error {
    ResponseLimit() : std::runtime_error("The rendering worker exceeded its response limit.") {}
};

ReaderRequest request(uint32_t command, const PageLayout &layout)
{
    return {ReaderProtocol,command,layout.size.width(),layout.size.height(),layout.font,layout.fixed,0,0,0,0};
}

// One deadline and byte budget cover the whole response, including every
// page of text. Check cancellation even while a partial frame is arriving.
class Response {
public:
    Response(QProcess &process, const std::atomic_bool &stop, ReaderRequest command,
             const QByteArray &spine = {}) : process(process), stop(stop)
    {
        timer.start();
        command.links = spine.size();
        require(!stop && process.write(reinterpret_cast<const char *>(&command),sizeof command) == sizeof command);
        if (!spine.isEmpty()) require(process.write(spine) == spine.size());
    }

    void receive(char *dest, qsizetype left)
    {
        while (left > 0) {
            require(!stop);
            if (timer.elapsed() >= 20000) throw ResponseLimit();
            const auto n = process.read(dest,left);
            require(n >= 0);
            if (!n) {
                require(process.state() != QProcess::NotRunning);
                process.waitForReadyRead(12);
            }
            dest += n;
            left -= n;
        }
    }

    ReaderReply header()
    {
        ReaderReply reply;
        receive(reinterpret_cast<char *>(&reply),sizeof reply);
        if (reply.size > remaining) throw ResponseLimit();
        remaining -= reply.size;
        return reply;
    }

    void bytes(QByteArray &data)
    {
        const auto frame = header();
        require(!frame.width && !frame.height);
        data.resizeForOverwrite(frame.size);
        receive(data.data(),frame.size);
    }

private:
    QProcess &process;
    const std::atomic_bool &stop;
    QElapsedTimer timer;
    uint32_t remaining = ReaderMaxBytes;
};

class Metadata {
public:
    explicit Metadata(const QByteArray &data) : rest(data) {}

    int number()
    {
        require(rest.size() >= 4);
        const int value = qFromBigEndian<qint32>(rest.data());
        rest = rest.sliced(4);
        return value;
    }

    QString title()
    {
        const int length = number();
        require(length >= 0 && length <= rest.size());
        const auto value = QString::fromUtf8(rest.first(length));
        rest = rest.sliced(length);
        return value.simplified().left(512);
    }

    bool empty() const { return rest.isEmpty(); }

private:
    QByteArrayView rest;
};
}

ReaderProcess::ReaderProcess(const QString &path)
{
    // Never look for executable code in the book directory or on PATH.
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(QCoreApplication::applicationDirPath()+"/"+LIBRARY_READER_WORKER,{path});
    if (!process.waitForStarted(3000))
        throw std::runtime_error("The Library rendering worker could not start.");
}

ReaderProcess::~ReaderProcess()
{
    shutdown();
}

bool ReaderProcess::running() const
{
    return process.state() == QProcess::Running;
}

void ReaderProcess::shutdown()
{
    if (!running()) return;
    process.closeWriteChannel();
    if (!process.waitForFinished(75)) {
        process.kill();
        process.waitForFinished();
    }
}

ReadingIndex ReaderProcess::index(PageLayout layout, const QStringList &spine,
                                  const std::atomic_bool &stop, int *chapterBase)
{
    QByteArray links;
    require(spine.size() <= ReaderMaxPages);
    for (const auto &link : spine) {
        require(!link.contains(QChar::Null));
        links += link.toUtf8();
        links += '\0';
        require(links.size() <= ReaderMaxBytes);
    }
    auto abort = qScopeGuard([&] { shutdown(); });
    Response response(process,stop,request(chapterBase ? ReaderSection : ReaderIndex,layout),links);
    QByteArray data;
    response.bytes(data);
    if (data.isEmpty()) {
        // No unambiguous section preview. Continue with the full index.
        abort.dismiss();
        return {};
    }
    ReadingIndex result;
    Metadata meta(data);
    const int count = meta.number();
    const int base = meta.number();
    const int sections = meta.number();
    require(count > 0 && count <= ReaderMaxPages && base >= 0 && base <= ReaderMaxPages-count);
    require(chapterBase ? sections == 0 : (sections == spine.size() && base == 0));
    for (int i=0; i<sections; ++i) result.spinePages << meta.number();
    for (int i=0; ; ++i) {
        const int page = meta.number();
        if (!page) break;
        const int depth = meta.number();
        require(i < ReaderMaxHeadings && depth >= 0 && depth <= 16);
        const auto title = meta.title();
        if (page > 0 && page <= count && !title.isEmpty())
            result.contents << QVariantMap{{"page",page},{"level",depth},{"label",title}};
    }
    require(meta.empty());
    result.pages.reserve(count);
    try {
        for (int i=0; i<count; ++i) {
            response.bytes(data);
            result.pages << QString::fromUtf8(data);
        }
    } catch (const ResponseLimit &) {
        // The page count and outline are complete. Keep navigation and
        // discard partial search data. The guard closes this stream before
        // any raster request can consume its outstanding text.
        if (chapterBase || stop) return {};
        result.pages.clear();
        result.pages.resize(count);
        result.starts.fill(0,count);
        result.spinePages.clear();
        return result;
    }
    abort.dismiss();
    if (chapterBase) *chapterBase = base;
    result.finish(stop);
    if (stop) return {};
    return result;
}

QImage ReaderProcess::paint(PageLayout layout, int page, QSize raster, const std::atomic_bool &stop)
{
    auto command = request(ReaderPaint,layout);
    command.pixelWidth = raster.width();
    command.pixelHeight = raster.height();
    command.page = page;
    auto abort = qScopeGuard([&] { shutdown(); });
    Response response(process,stop,command);
    const auto [size,w,h] = response.header();
    QImage image;
    if (size || w || h) {
        require(w && w <= ReaderMaxSide && h && h <= ReaderMaxSide &&
                w*h <= ReaderMaxPixels && w*h*4 == size);
        image = QImage(w,h,QImage::Format_RGBA8888_Premultiplied);
        require(!image.isNull());
        response.receive(reinterpret_cast<char *>(image.bits()),size);
    }
    abort.dismiss();
    return image;
}
