#pragma once

#include <QCache>
#include <QMutex>
#include <QQuickAsyncImageProvider>
#include <QThreadPool>

// This is also the catalog import for shelf.h and its consumers. Duplicate
// imports produce duplicate Ninja dyndep inputs on incremental module builds.
import library.catalog;

class CoverResponse;

class Covers final : public QQuickAsyncImageProvider {
public:
    Covers();
    ~Covers() override;
    void setBooks(const QString &folder, const QList<Book> &books);
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &) override;
    void anticipate(const QStringList &keys, QSize box);
    struct Stats {
        int memory = 0, disk = 0, decoded = 0, warmed = 0, written = 0;
        qsizetype bytes = 0;
    };
    Stats stats() const;
    void waitForDone();

private:
    struct Request {
        QList<CoverResponse *> clients;
        bool running = false;
    };
    void submit(const QString &key, CoverResponse *response);
    void prepare(const QString &key);
    void persist(const QString &directory, const QString &key);

    mutable QMutex mutex;
    QHash<QString, QString> sources;
    QString directory;
    QSet<QString> ahead;
    QHash<QString, Request> pending;
    QCache<QString, QImage> images{64 * 1024 * 1024};
    Stats counters;
    QThreadPool readers, writer;
};
