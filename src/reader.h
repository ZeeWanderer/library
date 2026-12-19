#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <functional>
#include <memory>
#include <stop_token>

import library.rendering;

// Each window owns a small decoded neighborhood. A drag only samples
// resident textures, never an archive, a worker or a newly laid-out chapter.
class ReaderDocument : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool previewing READ previewing NOTIFY pagesChanged)
    Q_PROPERTY(int count READ count NOTIFY pagesChanged)
    Q_PROPERTY(bool available READ available NOTIFY pagesChanged)
    Q_PROPERTY(bool displayable READ displayable NOTIFY pagesChanged)
    Q_PROPERTY(QString location READ location NOTIFY pagesChanged)
    Q_PROPERTY(QVariantList contents READ contents NOTIFY indexChanged)
    Q_PROPERTY(QVariantList marks READ marks NOTIFY indexChanged)
    Q_PROPERTY(bool reflowing READ reflowing NOTIFY pagesChanged)
    Q_PROPERTY(int position READ position NOTIFY pagesChanged)
    Q_PROPERTY(bool rightToLeft READ rightToLeft NOTIFY pagesChanged)
    Q_PROPERTY(bool singlePages READ singlePages NOTIFY pagesChanged)
    Q_PROPERTY(bool fixedLayout READ fixedLayout NOTIFY pagesChanged)
    Q_PROPERTY(QString resumeWarning READ resumeWarning NOTIFY pagesChanged)
    Q_PROPERTY(QString error READ error NOTIFY pagesChanged)
    Q_PROPERTY(QString title READ title NOTIFY opened)
    Q_PROPERTY(QString author READ author NOTIFY opened)
public:
    ~ReaderDocument() override;
    int count() const { return total; }
    bool previewing() const { return preview.page != 0; }
    bool available() const { return total && !previewing() && !reflowing() && !pending && displayable(); }
    bool displayable() const { return previewing() || ready(current - (current - 1) % 2,2); }
    QString location() const { return cursor; }
    QVariantList contents() const { return index.contents; }
    QVariantList marks() const;
    bool reflowing() const { return wanted != layout; }
    int position() const { return previewing() ? preview.page : current; }
    bool rightToLeft() const { return rtl; }
    bool singlePages() const { return single; }
    bool fixedLayout() const { return fixed; }
    QString resumeWarning() const { return warning; }
    Q_INVOKABLE void continueReading() { warning.clear(); emit pagesChanged(); }
    QString error() const { return failure; }
    QString title() const { return bookTitle; }
    QString author() const { return bookAuthor; }
    Q_INVOKABLE void open(const QString &path, const QString &fileId,
                          const QString &libraryRoot, const QString &libraryId);
    Q_INVOKABLE void settle(int page);
    Q_INVOKABLE void jump(int page, const QString &location = {});
    Q_INVOKABLE void repaginate(QSize page, QSize singlePage, int font, qreal pixelsPerUnit = 1);
    Q_INVOKABLE void choose(const QUrl &url);
    Q_INVOKABLE void search(const QString &query);
    Q_INVOKABLE void mark(int page, const QString &kind, const QString &body, const QString &existing = {});
    Q_INVOKABLE bool ready(int page, int columns) const;
    QImage image(int page) const { return (previewing() ? preview.pages : pages).value(page); }
signals:
    void pagesChanged();
    void opened();
    void indexChanged();
    void found(QVariantList results);
    void chosen(QString path);
private:
    void prepare();
    void flushProgress();
    void write(std::function<void()> task);
    std::function<void()> pendingExport;
    bool embeddedProgress = false;
    ReaderRenderer *worker = nullptr;
    PageLayout wanted, layout;
    QSize openingSingle;
    ReadingIndex index;
    // One previous layout suffices for windowed/fullscreen toggles. Keep
    // just its visible spread, never a second full prefetch neighborhood.
    struct Previous {
        PageLayout layout;
        ReadingIndex index;
        QHash<int,QImage> pages;
    } previous;
    // Paint only. Interactions continue to use a complete index.
    struct Preview {
        int page = 0;
        QHash<int,QImage> pages;
    } preview;
    QVariantList annotations;
    QString cursor, pendingLocation;
    int pending = 0;
    QString path, fileId, root, libraryId, failure, warning;
    QString localState, bookTitle, bookAuthor;
    std::stop_source searchStop;
    bool announced = false;
    QHash<int,QImage> pages;
    int current = 1, total = 0;
    bool rtl = false, single = false, fixed = false, working = false;
    std::shared_ptr<std::atomic_bool> stopped = std::make_shared<std::atomic_bool>(false);
};

class ReaderLeaf : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(ReaderDocument *document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(int number READ number WRITE setNumber NOTIFY numberChanged)
public:
    ReaderLeaf() { setFlag(ItemHasContents); }
    ReaderDocument *document() const { return book; }
    void setDocument(ReaderDocument *value);
    int number() const { return page; }
    void setNumber(int value);
signals:
    void documentChanged();
    void numberChanged();
protected:
    QSGNode *updatePaintNode(QSGNode *, UpdatePaintNodeData *) override;
private:
    void refresh();
    QPointer<ReaderDocument> book;
    int page = 0;
    QImage sheet;
    bool dirty = false;
};
