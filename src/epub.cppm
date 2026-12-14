module;

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QXmlStreamReader>
#include <memory>
#include <stdexcept>
#include <zip.h>

export module library.epub;

export struct Publication {
    QString title, author, locator, timestamp;
    QByteArray cover;
};

namespace {
using Archive = std::unique_ptr<zip_t, decltype(&zip_discard)>;

QByteArray member(zip_t *archive, const QString &name, quint64 limit = 8 * 1024 * 1024)
{
    zip_stat_t info;
    if (zip_stat(archive, name.toUtf8(), 0, &info) || info.size > limit)
        return {};
    std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(
        zip_fopen_index(archive, info.index, 0), zip_fclose);
    if (!file)
        return {};
    QByteArray bytes(info.size, Qt::Uninitialized);
    if (zip_fread(file.get(), bytes.data(), info.size) != qint64(info.size))
        return {};
    return bytes;
}

void readProgress(const QByteArray &data, Publication &book)
{
    const QByteArray prefix("encoding=json+base64:");
    if (!data.startsWith(prefix))
        return;
    const auto rows = QJsonDocument::fromJson(QByteArray::fromBase64(data.mid(prefix.size()))).array();
    QDateTime newest;
    for (const auto &value : rows) {
        const auto row = value.toObject();
        if (row["type"] != "last-read" || row["removed"].toBool() || row["pos_type"] != "epubcfi")
            continue;
        const auto pos = row["pos"].toString();
        const auto timestamp = row["timestamp"].toString();
        const auto when = QDateTime::fromString(timestamp, Qt::ISODateWithMs);
        if (pos.startsWith("epubcfi(/") && when.isValid() && (!newest.isValid() || when > newest)) {
            book.locator = pos;
            book.timestamp = timestamp;
            newest = when;
        }
    }
}
}

export Publication readEpub(const QString &path, bool withCover = false)
{
    Archive archive(zip_open(QFile::encodeName(path), ZIP_RDONLY, nullptr), zip_discard);
    if (!archive)
        throw std::runtime_error("Could not open the EPUB archive.");
    QXmlStreamReader container(member(archive.get(), "META-INF/container.xml", 256 * 1024));
    QString package;
    while (!container.atEnd()) {
        container.readNext();
        if (container.isStartElement() && container.name() == u"rootfile") {
            package = container.attributes().value("full-path").toString();
            break;
        }
    }
    if (package.isEmpty())
        throw std::runtime_error("The EPUB has no package document.");

    Publication book;
    QXmlStreamReader xml(member(archive.get(), package));
    QString coverId, cover;
    QHash<QString, QString> images;
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement())
            continue;
        const auto name = xml.name();
        const auto attrs = xml.attributes();
        if (name == u"title" && book.title.isEmpty())
            book.title = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
        else if (name == u"creator" && book.author.isEmpty())
            book.author = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
        else if (withCover && name == u"meta" && attrs.value("name") == u"cover")
            coverId = attrs.value("content").toString();
        else if (withCover && name == u"item" && attrs.value("media-type").startsWith(u"image/")) {
            const QString href = attrs.value("href").toString();
            images.insert(attrs.value("id").toString(), href);
            if (attrs.value("properties").toString().simplified().split(' ').contains("cover-image"))
                cover = href;
        }
    }
    if (xml.hasError())
        throw std::runtime_error("The EPUB package document could not be read.");
    if (withCover) {
        if (cover.isEmpty() && !coverId.isEmpty())
            cover = images.value(coverId);
        const QUrl url(cover);
        if (!cover.isEmpty() && url.isRelative() && url.authority().isEmpty()) {
            const QString path = QDir::cleanPath(package.left(package.lastIndexOf('/') + 1)
                                                 + url.path(QUrl::FullyDecoded));
            if (!path.startsWith("../") && !path.startsWith('/'))
                book.cover = member(archive.get(), path, 32 * 1024 * 1024);
        }
    } else {
        readProgress(member(archive.get(), "META-INF/calibre_bookmarks.txt"), book);
    }
    return book;
}
