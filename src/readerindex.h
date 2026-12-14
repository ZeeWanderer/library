#pragma once

#include <QSize>
#include <QVariantList>
#include <QStringList>
#include <atomic>
#include <stop_token>

struct PageLayout {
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
    QVariantList search(const QString &query, std::stop_token stop = {}) const;
    static ReadingIndex parse(const QByteArray &data, const std::atomic_bool &stop, int *chapterBase = nullptr);
};
