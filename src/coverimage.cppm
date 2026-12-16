module;

#include <QByteArray>
#include <QJsonObject>
#include <QSize>
#include <QString>

export module library.coverimage;

// Validated before opening a catalog transaction. Keep exactly the bytes
// that were previewed, even if the source later changes or disappears.
export class CoverImage {
public:
    static constexpr int maxBytes = 24 * 1024 * 1024;
    static CoverImage fromFile(const QString &path);
    static CoverImage decode(QByteArray bytes, const QString &source);
    CoverImage optimized(int maxEdge, int quality) const;
    CoverImage forSlot(const QString &format) const;
    QString key() const { return digest; }
    QString path() const;
    QJsonObject details() const;
    const QByteArray &bytes() const { return original; }
    const QByteArray &thumbnail() const { return small; }

private:
    QByteArray original, small;
    QString digest, extension, origin;
    QSize size;
};
