#pragma once

#include "catalog.h"
#include "covers.h"
#include <QObject>
#include <QFileSystemWatcher>
#include <QSet>
#include <QTimer>
#include <QThreadPool>
#include <QUrl>
#include <functional>

class Shelf final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString root READ root NOTIFY changed)
    Q_PROPERTY(QString selectedSection READ selectedSection NOTIFY changed)
    Q_PROPERTY(QStringList collections READ collections NOTIFY changed)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool filtered READ filtered NOTIFY changed)
    Q_PROPERTY(qint64 version READ version NOTIFY changed)
public:
    explicit Shelf(Covers *covers);
    QString selectedSection() const { return selected; }
    QString root() const { return folder; }
    bool busy() const { return loading; }
    bool filtered() const { return !search.isEmpty(); }
    qint64 version() const { return generation; }
    QStringList collections() const;
    QVariantList entries() const { return entriesFor(selected); }
    Q_INVOKABLE QVariantList entriesFor(const QString &section) const;
    Q_INVOKABLE void open(const QUrl &directory);
    Q_INVOKABLE void create(const QUrl &directory, const QString &name);
    Q_INVOKABLE void add(const QList<QUrl> &files, const QString &section);
    Q_INVOKABLE void launch(const QString &fileId);
    Q_INVOKABLE void filter(const QString &section, const QString &query);
    Q_INVOKABLE void anticipate(const QStringList &keys, int width) { covers->anticipate(keys,width); }
    Q_INVOKABLE void saveCollection(const QString &original, const QString &name, qint64 snapshot);
    Q_INVOKABLE void reorderWork(const QString &work, const QString &target, qint64 snapshot);
    Q_INVOKABLE void shiftCollection(const QString &name, int offset, qint64 snapshot);
    Q_INVOKABLE void move(const QStringList &works, const QString &destination, qint64 snapshot);
    Q_INVOKABLE void editBook(const QString &work, qint64 revision, const QVariantMap &patch);
signals:
    void changed();
    void busyChanged();
    void edited();
    void problem(const QString &message);
private:
    using Edit = std::function<void(Catalog &)>;
    void load(QString path, bool create, QList<QUrl> files = {}, QString section = {}, bool refresh = false,
              Edit edit = {});
    void patch(const QString &tool, QJsonObject arguments);
    void updateNewBooks(const QString &openedWork = {});
    Covers *covers;
    QString folder, libraryId, selected, search;
    QList<Book> books;
    QSet<QString> newBooks;
    QList<Collection> sections;
    QFileSystemWatcher updates;
    QTimer debounce;
    qint64 generation = -1;
    quint64 loadSerial = 0;
    bool loading = false;
    // Join only this shelf's work during teardown, after QML has shut down.
    QThreadPool jobs;
};
