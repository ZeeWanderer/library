module;

#include "readerwire.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <sys/file.h>

module library.rendering;

namespace {
// Closing a view only requests cancellation. Join the process worker during
// application teardown, after QML has released the document.
class RenderThread final : public QThread {
public:
    using QThread::QThread;
    ~RenderThread() override { quit(); wait(); }
};

QSize rasterSize(const PageLayout &layout)
{
    const auto pixels = layout.size*layout.pixelsPerUnit;
    const qint64 area = qint64(pixels.width())*pixels.height();
    const int side = std::max(pixels.width(),pixels.height());
    // With a 2:1 mapping the linear sampler integrates all four texels.
    // An arbitrary reduction can skip thin strokes entirely. Prefer a
    // native-density page once a supersampled pair would exceed the cap.
    if (area <= ReaderMaxPixels/4 && side <= ReaderMaxSide/2) return pixels*2;
    if (area <= ReaderMaxPixels && side <= ReaderMaxSide) return pixels;
    const auto factor = std::min(std::sqrt(double(ReaderMaxPixels)/area),double(ReaderMaxSide)/side);
    return {std::max(1,int(pixels.width()*factor)),std::max(1,int(pixels.height()*factor))};
}
}

ReaderRenderer *ReaderRenderer::create()
{
    auto *thread = new RenderThread(qApp);
    thread->setObjectName("ReaderRenderer");
    auto *worker = new ReaderRenderer;
    worker->moveToThread(thread);
    connect(thread,&QThread::finished,worker,&QObject::deleteLater);
    connect(thread,&QThread::finished,thread,&QObject::deleteLater);
    thread->start();
    return worker;
}

ReaderRenderer::~ReaderRenderer() = default;

ReaderProcess &ReaderRenderer::connection()
{
    if (!stream || !stream->running()) stream = std::make_unique<ReaderProcess>(source.absoluteFilePath());
    return *stream;
}

ReadingIndex ReaderRenderer::open(const QString &path, PageLayout layout,
                                 const QStringList &spine, const std::atomic_bool &stop,
                                 const QString &location, const Preview &preview)
{
    if (stop) return {};
    // Hold a shared lock across page requests. Replacing an archive while
    // MuPDF is paging would invalidate this session's page index.
    if (path.endsWith(".epub",Qt::CaseInsensitive) && openBook.fileName() != path) {
        openBook.close();
        openBook.setFileName(path);
        if (!openBook.open(QIODevice::ReadOnly) || ::flock(openBook.handle(),LOCK_SH | LOCK_NB)) {
            openBook.setFileName({});
            throw std::runtime_error("Cannot open this book while its file is being updated.");
        }
    }
    const QFileInfo file(path);
    if (source != file || source.size() != file.size() ||
        source.metadataChangeTime() != file.metadataChangeTime()) stream.reset();
    source = file;
    source.stat();

    const auto parts = location.split(':');
    const int section = parts.size() == 7 && parts.first() == "text-v2" ? parts[1].toInt() : 0;
    int page = 0;
    if (location.isEmpty()) {
        page = 1;
    } else if (section > 0 && section <= spine.size()) {
        int base = -1;
        const auto local = connection().index(layout,spine.mid(section-1,2),stop,&base);
        if (base >= 0 && !local.pages.isEmpty()) {
            const auto cursor = QString("text-v1:%1:%2:1:%3").arg(parts[2],parts[4],parts[6]);
            page = base+local.pageAt(cursor);
        }
    }
    if (page && !stop) {
        const int first = page - (page-1)%2;
        const auto pages = paint({first,first+1},layout,stop);
        if (!pages.isEmpty()) preview(page,pages);
    }
    if (stop) return {};
    return connection().index(layout,spine,stop);
}

ReaderRenderer::Pages ReaderRenderer::paint(const QList<int> &numbers, PageLayout layout,
                                             const std::atomic_bool &stop)
{
    const QFileInfo current(source.filePath());
    if (!current.isFile() || current.size() != source.size() ||
        current.metadataChangeTime() != source.metadataChangeTime()) {
        stream.reset();
        return {};
    }
    Pages pages;
    const auto raster = rasterSize(layout);
    for (int number : numbers) {
        if (stop) return {};
        auto image = connection().paint(layout,number,raster,stop);
        if (!image.isNull()) pages.insert(number,std::move(image));
    }
    return pages;
}
