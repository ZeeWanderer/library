#pragma once

#include <QSize>
#include <QVariantList>
#include <QStringList>
#include <atomic>
#include <functional>

struct PageLayout {
    QSize size{500,694};
    int font = 19;
    bool operator==(const PageLayout &) const = default;
};

// A location is a cursor in the continuous text, plus context for editions
// that reflow differently. Cached page numbers are only a last resort.
struct ReadingIndex {
    QString text;
    QList<int> starts;
    QList<int> spinePages; // First page of each EPUB spine document, one-based
    QStringList pages;
    QVariantList contents;
    QString location(int page, int offset = 0) const;
    int pageAt(const QString &location) const;
    int pageFor(int offset) const;
    QStringView sectionText(int section) const;
    QVariantList search(const QString &query) const;
    // Resolve the spread against the new index before closing its renderer.
    using SelectSpread = std::function<int(const ReadingIndex &)>;
    using ShowSpread = std::function<void(QByteArrayView,int,bool)>;
    static ReadingIndex build(const QString &tool, const QString &path, PageLayout layout,
                              const QStringList &spine, const std::atomic_bool &stop,
                              const QString &location, QSize raster, const SelectSpread &select, const ShowSpread &show);
};

bool runMuPDF(const QString &tool, const QStringList &args, const std::atomic_bool &stop,
              QByteArray &output, QByteArray &diagnostics);
