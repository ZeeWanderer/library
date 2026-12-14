#pragma once

#include <QDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <QVariant>
#include <functional>
#include <optional>
#include "coverimage.h"

struct Import {
    QString source;
    QString section;
    // Explicit associations only. Never infer shared identity from the filename.
    QString editionId;
    QString releaseId;
    int releaseRevision = 0;
};

struct Book {
    QString workId, editionId, fileId;
    QString title, author, section, path, locator;
    QString series, sequence, tags, originalPath, coverPath;
    qint64 revision = 0;
    QString coverKey;
    bool customCover = false;
    QString originalCoverPath, originalCoverKey;
};

struct Collection { QString id, name; qint64 revision; };

// Each instance belongs to its calling thread. Keep connections out of QML.
class Catalog final {
public:
    static QString create(const QString &path);
    enum class Access { Desktop, ReadOnly, Curation };
    struct Snapshot {
        qint64 generation;
        QList<Collection> sections;
        QList<Book> books;
    };
    explicit Catalog(const QString &path, Access access = Access::Desktop, const QString &expectedId = {});
    QList<Collection> collections() const;
    qint64 generation() const;
    std::optional<Snapshot> snapshot(qint64 previous = -1) const;
    Q_DISABLE_COPY_MOVE(Catalog)

    QString id() const { return libraryId; }
    void refreshInstructions() const;
    QString importFile(const Import &request, QString *isbn = nullptr);
    void moveWorks(const QStringList &works, const QString &destination, qint64 expectedGeneration);
    void reorderWork(const QString &work, const QString &target, qint64 expectedGeneration);
    void shiftCollection(const QString &name, int offset, qint64 expectedGeneration);
    QList<Book> books() const;
    QString filePath(const QString &fileId) const;
    struct Position { QString locator, timestamp; };
    Position readingPosition(const QString &fileId) const;
    void saveLocation(const QString &fileId, const QString &location);
    QVariantList readerMarks(const QString &fileId) const;
    void setReaderMark(const QString &fileId, const QString &location, const QString &kind,
                       const QString &body, bool remove);

private:
    friend class Curation;
    bool hasCoverChoices() const;
    QJsonObject coverDetails(const QString &work) const;
    void writeCover(const QString &work, const CoverImage *image);
    void writeReaderState(const QString &fileId, const std::function<void()> &write);
    void editShelf(qint64 expectedGeneration, const std::function<bool()> &edit);
    void recordAcquisition(const QString &release, qint64 revision, const QString &file);
    struct Connection {
        QSqlDatabase db;
        explicit Connection(const QString &path, bool initialize, bool readOnly);
        ~Connection();
    };
    Catalog(const QString &path, bool initialize, Access access = Access::Desktop, const QString &expectedId = {});
    void checkIdentity() const;
    void recoverPublication();
    QSqlQuery query(const QString &sql, const QVariantList &args = {}) const;
    QString booksId() const;
    QSqlQuery queryShelves(const QString &sql, const QVariantList &args = {}) const;
    void ensureDestination(const QString &id);
    qint64 reserveFront(const QString &sectionId, qsizetype count);
    QString checkedFile(const QString &id, const QString &relative) const;
    QDir root;
    Connection connection;
    const Access mode;
    QString libraryId;
    QString databaseIdentity;
};
