#pragma once

#include "catalog.h"
#include <QJsonArray>
#include <QJsonObject>

// One local catalog per session. Each call checks identity on a fresh connection.
class Curation final {
public:
    Curation(const QString &directory, bool readOnly);
    QJsonArray tools() const;
    QJsonObject call(const QString &tool, const QJsonObject &args);
    void stage(const CoverImage &image) { staged = image; }
    QByteArray thumbnail() const { return staged.thumbnail(); }

private:
    QString root, libraryId;
    bool readOnly;
    CoverImage staged;
    QJsonObject search(Catalog &catalog, const QJsonObject &args) const;
    QJsonObject inspect(Catalog &catalog, const QString &id, const QJsonObject &args) const;
    QJsonObject read(Catalog &catalog, const QString &tool, const QJsonObject &args) const;
    QJsonObject change(Catalog &catalog, const QString &tool, const QJsonObject &args) const;
};
