#pragma once

#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <functional>
#include <stop_token>

import library.coverimage;

// Editor-only transient state. An abandoned request cannot replace the
// next editor's selection. Network and decoding work live off the GUI thread.
class BookLookup final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    ~BookLookup() override { request.request_stop(); }
    bool busy() const { return running; }
    QString error() const { return message; }
    CoverImage selected() const { return draft; }
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clear();
    Q_INVOKABLE void search(const QString &provider, const QString &query, int offset);
    Q_INVOKABLE void local(const QUrl &file);
    Q_INVOKABLE void preview(int coverId);
    Q_INVOKABLE void choose() { draft = candidate; }
signals:
    void changed();
    void results(QVariantMap page);
    void artwork(QString key, QString thumbnail, bool local);
private:
    struct Reply {
        QVariantMap page;
        CoverImage image;
        QString error;
    };
    void run(std::function<Reply(std::stop_token)> job, bool local = false);
    CoverImage candidate, draft;
    std::stop_source request;
    bool running = false;
    QString message;
};
