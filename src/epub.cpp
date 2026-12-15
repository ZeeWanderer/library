module;

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QStringList>
#include <QStringView>
#include <QUrl>
#include <QXmlStreamReader>
#include <limits>
#include <memory>
#include <stdexcept>
#include <zip.h>

module library.epub;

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

constexpr auto bookmarks = "META-INF/calibre_bookmarks.txt";
const QByteArray marker("encoding=json+base64:");

QJsonArray annotations(const QByteArray &data)
{
    if (!data.startsWith(marker)) return {};
    auto encoded = data.mid(marker.size());
    encoded.replace("\n","").replace("\r","");
    return QJsonDocument::fromJson(QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors)).array();
}

int readProgress(const QJsonArray &rows, Publication &book)
{
    int selected = -1;
    QDateTime newest;
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toObject();
        if (row["type"] != "last-read" || row["removed"].toBool() || row["pos_type"] != "epubcfi")
            continue;
        const auto pos = row["pos"].toString();
        const auto timestamp = row["timestamp"].toString();
        const auto when = QDateTime::fromString(timestamp, Qt::ISODateWithMs);
        if (pos.startsWith("epubcfi(/") && when.isValid() && (!newest.isValid() || when > newest)) {
            book.locator = pos;
            book.timestamp = timestamp;
            newest = when;
            selected = i;
        }
    }
    return selected;
}

// A single old viewer cursor can be upgraded without dropping any legacy
// bookmarks. Leave mixed or unrecognized files entirely alone.
void readLegacy(const QByteArray &data, Publication &book)
{
    if (!data.startsWith("calibre_current_page_bookmark") || data.size() > 4096) return;
    const auto line = QString::fromUtf8(data.trimmed());
    if (line.contains('\n') || line.contains('\r')) return;
    const auto fields = line.split("*|!|?|*");
    if (fields.size() != 3 || fields[0] != "calibre_current_page_bookmark") {
        static const QRegularExpression selector(R"(^calibre_current_page_bookmark\^\d+#.+\|[\d.]+$)");
        book.legacyProgress = selector.match(line).hasMatch();
        return;
    }
    bool ok;
    const int spine = fields[1].toInt(&ok);
    if (!ok || spine < 0 || spine >= book.spine.size()) return;
    if (!fields[2].startsWith("/2")) {
        const double fraction = fields[2].toDouble(&ok);
        book.legacyProgress = ok && fraction >= 0 && fraction <= 1;
        return;
    }
    book.legacyProgress = true;
    book.locator = QString("epubcfi(/%1%2)").arg(2*(spine+1)).arg(fields[2]);
    book.timestamp = "1970-01-01T00:00:00Z";
}
}

Publication calibreAnnotations(const QByteArray &json)
{
    Publication book;
    readProgress(QJsonDocument::fromJson(json).array(),book);
    return book;
}

Publication readEpub(const QString &path, bool withCover, bool withSpine)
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
    QHash<QString, QString> images, manifest;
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
        else if (withSpine && name == u"item")
            manifest.insert(attrs.value("id").toString(),attrs.value("href").toString());
        else if (withSpine && name == u"itemref")
            book.spine << attrs.value("idref").toString();
        else if (name == u"spine")
            book.rightToLeft = attrs.value("page-progression-direction") == u"rtl";
        else if (name == u"meta" && attrs.value("property") == u"rendition:layout")
            book.fixedLayout = xml.readElementText().trimmed() == "pre-paginated";
        else if (name == u"meta" && attrs.value("property") == u"rendition:spread")
            book.singlePages = xml.readElementText().trimmed() == "none";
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
    for (auto &entry : book.spine) {
        const QUrl url(manifest.value(entry));
        entry = url.isEmpty() || !url.isRelative() ? QString{} :
            QDir::cleanPath(package.left(package.lastIndexOf('/') + 1) + url.path(QUrl::FullyDecoded));
    }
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
        const auto data = member(archive.get(),bookmarks);
        if (readProgress(annotations(data),book) < 0 && withSpine) readLegacy(data,book);
    }
    return book;
}

QString readingText(QStringView source)
{
    QString result;
    for (const auto c : source)
        if (c.isLetterOrNumber()) result += c;
    return result;
}

TextAnchor TextAnchor::at(QStringView text, int section, int offset)
{
    if (section < 1 || offset < 0 || offset > text.size()) return {};
    return {text.left(offset).right(120).toString(),text.sliced(offset).left(120).toString(),section,offset};
}

// Both directions use the same passage test. A publisher can hide text from
// the renderer, so a rendered character count alone is not a DOM offset.
int TextAnchor::resolve(QStringView text) const
{
    if (offset < 0) return -1;
    for (int width : {120,48,16}) {
        const auto left = before.right(width);
        const auto needle = left + after.left(width);
        if (needle.isEmpty()) return text.isEmpty() ? 0 : -1;
        const int start = offset - int(left.size());
        if (start >= 0 && text.mid(start,needle.size()) == needle) return offset;
        if (needle.size() < 16) continue;
        const auto found = text.indexOf(needle);
        if (found >= 0 && text.indexOf(needle,found+1) < 0) return int(found + left.size());
    }
    return -1;
}

namespace {
// CFI element steps are even. Text between two elements has the intervening
// odd step, even when XML splits it across entity or CDATA boundaries.
template<class Visit>
bool visitBody(const QByteArray &data, Visit visit)
{
    QXmlStreamReader xml(data);
    struct Element { QString path; int children = 0, offset = 0; };
    QList<Element> elements;
    int size = 0;
    bool body = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            if (elements.size() > 128) return false;
            QString node;
            if (!elements.isEmpty()) {
                auto &parent = elements.last();
                parent.offset = 0;
                node = parent.path + "/" + QString::number(2 * ++parent.children);
            }
            if (elements.size() == 1 && xml.name() == u"body") {
                body = true;
                node = "/4"; // The HTML DOM always has a head.
            }
            elements.append(Element{node});
        } else if (xml.isEndElement() && !elements.isEmpty()) {
            elements.removeLast();
        } else if (xml.isCharacters() && !elements.isEmpty() && elements.last().path.startsWith("/4")) {
            auto &parent = elements.last();
            size += xml.text().size();
            if (size > 8*1024*1024) return false;
            visit(parent.path + "/" + QString::number(2*parent.children + 1),parent.offset,xml.text());
            parent.offset += xml.text().size();
        }
    }
    return body && !xml.hasError();
}

QString calibrePoint(const QByteArray &data, const TextAnchor &point)
{
    QString text;
    if (!visitBody(data,[&](const QString &, int, QStringView run) { text += readingText(run); })) return {};
    int remaining = point.resolve(text);
    if (remaining < 0) return {};
    const auto prefix = QString("epubcfi(/%1/2").arg(2*point.section);
    if (text.isEmpty()) return prefix + "/4@0:" + QString::number(point.vertical,'g',9) + ")";
    QString result;
    visitBody(data,[&](const QString &node, int base, QStringView run) {
        if (!result.isEmpty()) return;
        for (int i = 0; i < run.size(); ++i) {
            if (run[i].isLetterOrNumber() && remaining-- == 0) {
                result = prefix + node + ":" + QString::number(base+i) + ")";
                return;
            }
        }
    });
    return result;
}

bool replaceMember(zip_t *archive, zip_int64_t index, const QByteArray &data)
{
    auto *source = zip_source_buffer(archive,data.constData(),data.size(),0);
    if (!source) return false;
    if (zip_file_replace(archive,index,source,0) == 0) return true;
    zip_source_free(source);
    return false;
}
}

TextAnchor epubAnchor(const QString &path, const Publication &book, QString cfi)
{
    if (cfi.size() > 2048 || cfi.contains('^')) return {};
    static const QRegularExpression assertion(R"(\[[^\[\]]*\])");
    static const QRegularExpression point(R"(^epubcfi\(/6/(\d+)!((?:/\d+)+):(\d+)\)$)");
    static const QRegularExpression calibre(R"(^epubcfi\(/(\d+)/2((?:/\d+)+)(?::(\d+))?\)$)");
    static const QRegularExpression plate(R"(^epubcfi\(/(\d+)/2/4@0:(\d+(?:\.\d+)?)\)$)");
    cfi.remove(assertion);
    const auto image = plate.match(cfi);
    if (image.hasMatch()) {
        const int step = image.captured(1).toInt();
        const double vertical = image.captured(2).toDouble();
        if (step < 2 || step % 2 || step/2 > book.spine.size() || vertical > 100) return {};
        return {{},{},step/2,0,vertical};
    }
    auto match = point.match(cfi);
    if (!match.hasMatch()) match = calibre.match(cfi);
    if (!match.hasMatch()) return {};
    const int step = match.captured(1).toInt();
    if (step < 2 || step % 2 || step/2 > book.spine.size()) return {};
    const QString target = match.captured(2);
    if (target == "/4" && !match.hasCaptured(3)) return {{},{},step/2,0};
    bool ok;
    const auto offset = match.captured(3).toInt(&ok);
    if (!ok) return {};
    const QString file = book.spine.at(step/2-1);
    Archive archive(zip_open(QFile::encodeName(path),ZIP_RDONLY,nullptr),zip_discard);
    if (!archive || file.isEmpty()) return {};
    QString text;
    int cursor = -1;
    const bool valid = visitBody(member(archive.get(),file),[&](const QString &node, int base, QStringView run) {
        if (target == node && offset >= base && offset-base <= run.size())
            cursor = int(text.size() + readingText(run.left(offset-base)).size());
        text += readingText(run);
    });
    return valid ? TextAnchor::at(text,step/2,cursor) : TextAnchor{};
}

bool updateEpubPosition(const QString &copy, const TextAnchor &point, const QString &timestamp)
{
    auto book = readEpub(copy,false,true);
    if (point.section < 1 || point.section > book.spine.size()) return false;
    Archive archive(zip_open(QFile::encodeName(copy),ZIP_CHECKCONS,nullptr),zip_discard);
    if (!archive || zip_name_locate(archive.get(),"META-INF/signatures.xml",0) >= 0) return false;
    const auto index = zip_name_locate(archive.get(),bookmarks,0);
    auto rows = annotations(member(archive.get(),bookmarks));
    if (book.legacyProgress)
        rows.append(QJsonObject{{"type","last-read"},{"pos_type","epubcfi"}});
    const int selected = book.legacyProgress ? 0 : readProgress(rows,book);
    if (index < 0 || selected < 0) return false;
    const auto cfi = calibrePoint(member(archive.get(),book.spine[point.section-1]),point);
    if (cfi.isEmpty()) return false;
    auto row = rows.at(selected).toObject();
    row["pos"] = cfi;
    row["timestamp"] = timestamp;
    rows[selected] = row;
    const auto encoded = QJsonDocument(rows).toJson(QJsonDocument::Compact).toBase64();
    QByteArray data = marker;
    for (int i = 0; i < encoded.size(); i += 80) data += '\n' + encoded.mid(i,80);
    if (data.size() > 8*1024*1024 || !replaceMember(archive.get(),index,data) || zip_close(archive.get())) return false;
    archive.release();
    return true;
}

QJsonObject epubInventory(const QString &path)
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
