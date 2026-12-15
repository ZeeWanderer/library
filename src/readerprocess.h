#pragma once

#include "readerindex.h"
#include <QImage>
#include <QProcess>

// Owned and called only by the document's render thread. An interrupted
// exchange invalidates the connection, including any buffered output.
class ReaderProcess final {
public:
    explicit ReaderProcess(const QString &path);
    ~ReaderProcess();
    bool running() const;
    ReadingIndex index(PageLayout layout, const QStringList &spine, const std::atomic_bool &stop,
                       int *chapterBase = nullptr);
    QImage paint(PageLayout layout, int page, QSize raster, const std::atomic_bool &stop);

private:
    void shutdown();
    QProcess process;
};
