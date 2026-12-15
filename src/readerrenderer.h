#pragma once

#include "readerindex.h"
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <functional>
#include <memory>

class ReaderProcess;

// One document, one renderer thread. Page requests on a warm layout reuse
// the open book. All process I/O and destruction happen on that same thread.
class ReaderRenderer final : public QObject {
public:
    using Pages = QHash<int,QImage>;
    using Preview = std::function<void(int,const Pages &)>;

    static ReaderRenderer *create();
    ~ReaderRenderer() override;
    ReadingIndex open(const QString &path, PageLayout layout,
                      const QStringList &spine, const std::atomic_bool &stop,
                      const QString &location, const Preview &preview);
    Pages paint(const QList<int> &numbers, PageLayout layout, const std::atomic_bool &stop);
private:
    ReaderRenderer() = default;
    ReaderProcess &connection();
    std::unique_ptr<ReaderProcess> stream;
    QFileInfo source;
};
