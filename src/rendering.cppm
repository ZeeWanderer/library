module;

#include <QFileInfo>
#include <QFile>
#include <QImage>
#include <QObject>
#include <QProcess>
#include <QSize>
#include <QStringList>
#include <QVariantList>
#include <atomic>
#include <functional>
#include <memory>
#include <stop_token>

export module library.rendering;

export struct PageLayout {
    QSize size{500,694};
    int font = 19;
    // Sampling density changes the cached pictures, never text locations.
    qreal pixelsPerUnit = 1;
    bool fixed = false;
    bool sameFlow(const PageLayout &other) const
    {
        return size == other.size && font == other.font && fixed == other.fixed;
    }
    bool operator==(const PageLayout &) const = default;
};

// A location is a cursor in the continuous text, plus context for editions
// that reflow differently. Cached page numbers are only a last resort.
export struct ReadingIndex {
    QString text;
    QList<int> starts;
    QList<int> spinePages; // First page of each EPUB spine document, one-based
    QStringList pages;
    QVariantList contents;
    QString location(int page, int offset = 0) const;
    int pageAt(const QString &location, QString *resolvedCursor = nullptr, bool verify = false) const;
    int pageFor(int offset) const;
    QStringView sectionText(int section) const;
    QVariantList search(const QString &query, std::stop_token stop = {}) const;
    void finish(const std::atomic_bool &stop);
};

// Owned and called only by the document's render thread. An interrupted
// exchange invalidates the connection, including any buffered output.
export class ReaderProcess final {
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

// One document, one renderer thread. Page requests on a warm layout reuse
// the open book. All process I/O and destruction happen on that same thread.
export class ReaderRenderer final : public QObject {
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
    QFile openBook;
};
