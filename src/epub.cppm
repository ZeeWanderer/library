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
#include <limits>
#include <stdexcept>
#include <zip.h>

export module library.epub;

export struct Publication {
    QString title, author, locator, timestamp, isbn;
    QByteArray cover;
};

namespace {
// Never use a filename, UUID or arbitrary identifier for automatic lookup.
QString isbn13(QString value, bool explicitIsbn)
{
    value = value.trimmed().toUpper();
    if (value.startsWith("URN:ISBN:")) {
        value.remove(0,9);
        explicitIsbn = true;
    }
    value.remove('-').remove(' ');
    const bool shortCode = value.size() == 10;
    // A bare ten-digit identifier can just be a local serial number.
    if (shortCode && !explicitIsbn) return {};
    if (!shortCode && (value.size() != 13 || (!value.startsWith("978") && !value.startsWith("979"))))
        return {};
    int check = 0;
    for (int i = 0; i < value.size(); ++i) {
        int n = value[i].unicode() - '0';
        if (shortCode && i == 9 && value[i] == 'X') n = 10;
        else if (n < 0 || n > 9) return {};
        check += n * (shortCode ? 10 - i : (i % 2 ? 3 : 1));
    }
    if (check % (shortCode ? 11 : 10)) return {};
    if (!shortCode) return value;
    value = "978" + value.left(9);
    check = 0;
    for (int i = 0; i < 12; ++i)
        check += value[i].digitValue() * (i % 2 ? 3 : 1);
    return value + QString::number((10 - check % 10) % 10);
}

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
    bool ambiguous = false;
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
        else if (name == u"identifier" && xml.namespaceUri() == u"http://purl.org/dc/elements/1.1/") {
            auto scheme = attrs.value("http://www.idpf.org/2007/opf","scheme");
            if (scheme.isEmpty()) scheme = attrs.value("scheme");
            if (!scheme.isEmpty() && scheme.compare(u"ISBN",Qt::CaseInsensitive) != 0) continue;
            const bool explicitIsbn = !scheme.isEmpty();
            const auto candidate = isbn13(xml.readElementText(QXmlStreamReader::SkipChildElements),explicitIsbn);
            if (!candidate.isEmpty()) {
                if (!book.isbn.isEmpty() && book.isbn != candidate) ambiguous = true;
                book.isbn = candidate;
            }
        }
        else if (withCover && name == u"meta" && attrs.value("name") == u"cover")
            coverId = attrs.value("content").toString();
        else if (withCover && name == u"item" && attrs.value("media-type").startsWith(u"image/")) {
            const QString href = attrs.value("href").toString();
            images.insert(attrs.value("id").toString(), href);
            if (attrs.value("properties").toString().simplified().split(' ').contains("cover-image"))
                cover = href;
        }
    }
    if (ambiguous) book.isbn.clear();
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

// Inventory central-directory records without expanding every illustration.
// This is an inspection aid, not a full EPUB conformance test.
export QJsonObject epubInventory(const QString &path)
{
    Archive archive(zip_open(QFile::encodeName(path),ZIP_RDONLY,nullptr),zip_discard);
    if (!archive) throw std::runtime_error("Cannot open EPUB archive.");
    const auto count = zip_get_num_entries(archive.get(),0);
    if (count < 0 || count > 50000) throw std::runtime_error("EPUB entry count is outside inspection limits.");
    int images = 0, encrypted = 0, documents = 0;
    qint64 compressed = 0, largest = 0;
    QString largestName;
    for (zip_int64_t i = 0; i < count; ++i) {
        zip_stat_t info;
        if (zip_stat_index(archive.get(),i,0,&info) || !info.name)
            throw std::runtime_error("Incomplete EPUB directory.");
        if (info.encryption_method != ZIP_EM_NONE) ++encrypted;
        const QString name = QString::fromUtf8(info.name);
        const QString ext = name.section('.',-1).toLower();
        if (ext == "xhtml" || ext == "html" || ext == "htm") ++documents;
        if (ext != "jpg" && ext != "jpeg" && ext != "png" && ext != "webp" && ext != "gif" &&
            ext != "avif" && ext != "svg") continue;
        if (info.comp_size > quint64(std::numeric_limits<qint64>::max() - compressed))
            throw std::runtime_error("Invalid EPUB entry sizes.");
        ++images;
        compressed += qint64(info.comp_size);
        if (qint64(info.comp_size) > largest) {
            largest = qint64(info.comp_size);
            largestName = name.left(240);
        }
    }
    const auto book = readEpub(path,true);
    QJsonObject summary{{"documents",documents},{"images",images},{"image_archive_bytes",compressed},
                        {"encrypted_entries",encrypted},{"declared_cover_bytes",book.cover.size()}};
    if (!book.isbn.isEmpty()) summary["isbn"] = book.isbn;
    if (largest) {
        summary["largest_image"] = largestName;
        summary["largest_image_archive_bytes"] = largest;
    }
    return summary;
}
