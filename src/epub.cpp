module;

#include <QByteArray>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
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
#include <QXmlStreamWriter>
#include <QSet>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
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

// Some EPUB 2 generators put the href into meta@content, or drop
// the extension from an image ID. Reuse only unique, manifest-bound matches.
struct Artwork {
    struct Image { QString id, href, type; };
    QList<Image> images;
    QString legacy, primary;
    bool conflict = false, guide = false;

    void visit(QStringView name, const QXmlStreamAttributes &attrs)
    {
        if (name == u"meta" && attrs.value("name") == u"cover") {
            if (!legacy.isEmpty()) conflict = true;
            legacy = attrs.value("content").toString();
        }
        if (name == u"reference" && attrs.value("type") == u"cover") guide = true;
        if (name != u"item" || !attrs.value("media-type").startsWith(u"image/")) return;
        const auto id = attrs.value("id").toString();
        images.append({id,attrs.value("href").toString(),attrs.value("media-type").toString()});
        if (attrs.value("properties").toString().simplified().split(' ').contains("cover-image")) {
            if (!primary.isEmpty() || id.isEmpty()) conflict = true;
            primary = id;
        }
    }

    Image resolve()
    {
        Image direct, hint;
        int candidates = 0;
        for (const auto &item : images) {
            if (!primary.isEmpty() && item.id == primary) direct = item;
            if (!legacy.isEmpty() && item.id == legacy) hint = item;
        }
        // Check legacy hrefs as well as IDs before trusting the EPUB 3
        // property. Conflicting declarations are fine for display only.
        if (hint.id.isEmpty() && !legacy.isEmpty()) {
            for (const auto &item : images) {
                if (item.href != legacy) continue;
                hint = item;
                if (++candidates > 1) conflict = true;
            }
        }
        if (!direct.id.isEmpty()) {
            if (!hint.id.isEmpty() && direct.id != hint.id) conflict = true;
            return direct;
        }
        if (!hint.id.isEmpty() || (!guide && legacy != "cover")) return hint;
        for (const auto &item : images) {
            const auto leaf = item.href.section('/',-1);
            if (leaf.section('.',0,0).compare("cover",Qt::CaseInsensitive) != 0) continue;
            if (++candidates > 1) { conflict = true; return {}; }
            hint = item;
        }
        return hint;
    }
};

QString memberPath(const QString &package, const QString &href)
{
    const QUrl url(href);
    if (href.isEmpty() || !url.isValid() || !url.isRelative() || !url.authority().isEmpty() ||
        url.path().startsWith('/') || url.hasQuery() || url.hasFragment()) return {};
    const auto path = QDir::cleanPath(package.left(package.lastIndexOf('/')+1) + url.path(QUrl::FullyDecoded));
    if (path.startsWith("../") || path.startsWith('/') || path.contains('\\') || path.contains(QChar::Null))
        return {};
    return path;
}

constexpr auto bookmarks = "META-INF/calibre_bookmarks.txt";
const QByteArray marker("encoding=json+base64:");

QJsonDocument annotations(const QByteArray &data)
{
    if (!data.startsWith(marker)) return {};
    auto encoded = data.mid(marker.size());
    encoded.replace("\n","").replace("\r","");
    return QJsonDocument::fromJson(QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors));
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

QString normalizedIsbn(const QString &value) { return isbn13(value,true); }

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
    Artwork artwork;
    bool ambiguous = false;
    QHash<QString, QString> manifest;
    QList<int> nonLinear;
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement())
            continue;
        const auto name = xml.name();
        const auto attrs = xml.attributes();
        if (withCover) artwork.visit(name,attrs);
        if (name == u"title" && book.title.isEmpty())
            book.title = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
        else if (name == u"creator" && book.author.isEmpty())
            book.author = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
        else if (withSpine && name == u"item")
            manifest.insert(attrs.value("id").toString(),attrs.value("href").toString());
        else if (withSpine && name == u"itemref") {
            auto &order = attrs.value("linear") == u"no" ? nonLinear : book.calibreOrder;
            order.append(int(book.spine.size()));
            book.spine << attrs.value("idref").toString();
        } else if (name == u"spine")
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
    }
    if (ambiguous) book.isbn.clear();
    if (xml.hasError())
        throw std::runtime_error("The EPUB package document could not be read.");
    // Calibre's viewer enumerates non-linear documents last. MuPDF and
    // standard package CFIs still address the unmodified OPF spine.
    book.calibreOrder.append(nonLinear);
    book.spineIds = book.spine;
    for (auto &entry : book.spine) {
        const QUrl url(manifest.value(entry));
        entry = url.isEmpty() || !url.isRelative() ? QString{} :
            QDir::cleanPath(package.left(package.lastIndexOf('/') + 1) + url.path(QUrl::FullyDecoded));
    }
    if (withCover) {
        const auto image = memberPath(package,artwork.resolve().href);
        if (!image.isEmpty())
            book.cover = member(archive.get(),image,32 * 1024 * 1024);
    } else {
        const auto data = member(archive.get(),bookmarks);
        if (readProgress(annotations(data).array(),book) < 0 && withSpine) readLegacy(data,book);
    }
    return book;
}

ReadingPosition viewerPosition(const QString &path)
{
    const auto key = QCryptographicHash::hash(path.toUtf8(),QCryptographicHash::Sha256).toHex();
    const QStringList roots{QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation),
        QDir::homePath()+"/.var/app/com.calibre_ebook.calibre/config"};
    ReadingPosition newest;
    for (const auto &root : roots) {
        QFile f(root+"/calibre/viewer/annots/"+key+".json");
        const QFileInfo info(f);
        if (!info.isFile() || info.isSymLink() || info.size() > 8*1024*1024 || !f.open(QIODevice::ReadOnly)) continue;
        const auto record = calibreAnnotations(f.read(8*1024*1024));
        if (!record.locator.isEmpty() && (newest.locator.isEmpty() ||
            QDateTime::fromString(record.timestamp,Qt::ISODateWithMs) > QDateTime::fromString(newest.timestamp,Qt::ISODateWithMs)))
            newest = {record.locator,record.timestamp,{},{},{},"viewer"};
    }
    return newest;
}

void includeEpubPositions(QList<ReadingPosition> &positions, const QString &path, const Publication &book)
{
    if (!book.locator.isEmpty()) positions.append({book.locator,book.timestamp,{},{},{},"embedded"});
    const auto viewer = viewerPosition(path);
    if (!viewer.locator.isEmpty()) positions.append(viewer);
    std::stable_sort(positions.begin(),positions.end(),[](const auto &a, const auto &b) {
        return QDateTime::fromString(a.timestamp,Qt::ISODateWithMs) > QDateTime::fromString(b.timestamp,Qt::ISODateWithMs);
    });
    QSet<QString> seen;
    positions.removeIf([&](const ReadingPosition &p) {
        if (seen.contains(p.locator)) return true;
        seen.insert(p.locator);
        return false;
    });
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
template<class Visit, class ElementVisitor = std::nullptr_t>
bool visitBody(const QByteArray &data, Visit visit, ElementVisitor start = nullptr)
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
            if constexpr (!std::is_same_v<ElementVisitor, std::nullptr_t>)
                if (body) start(node,xml);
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

QString calibrePoint(const QByteArray &data, const TextAnchor &point, ReadingPosition *saved = nullptr)
{
    QString text, original;
    if (!visitBody(data,[&](const QString &, int, QStringView run) {
        text += readingText(run);
        if (saved) original += run;
    })) return {};
    int remaining = point.resolve(text);
    if (remaining < 0) return {};
    const auto prefix = QString("epubcfi(/%1/2").arg(2*point.section);
    if (point.bodyStart) return prefix + "/4@0:0)";
    if (text.isEmpty()) return prefix + "/4@0:" + QString::number(point.vertical,'g',9) + ")";
    QString result;
    qsizetype start = 0;
    visitBody(data,[&](const QString &node, int base, QStringView run) {
        if (!result.isEmpty()) return;
        for (int i = 0; i < run.size(); ++i) {
            if (run[i].isLetterOrNumber() && remaining-- == 0) {
                result = prefix + node + ":" + QString::number(base+i) + ")";
                if (saved) {
                    const auto content = QStringView(original);
                    saved->quoteBefore = content.left(start+i).right(96).toString();
                    saved->quoteAfter = content.sliced(start+i).left(96).toString();
                }
                return;
            }
        }
        start += run.size();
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

namespace {
struct CfiPoint {
    QString target, parent;
    QHash<QString,QString> ids;
    int offset = 0;
    bool calibre = false;
    bool spatial = false;
    double vertical = 0;

    TextAnchor resolve(const QByteArray &data, int section) const
    {
        QString text;
        int cursor = -1, remaining = offset, images = 0, matched = 0;
        bool reached = false, image = false;
        const auto element = [&](const QString &node, const QXmlStreamReader &xml) {
            const bool illustration = xml.name() == u"img" || xml.name() == u"image";
            if (node == target) reached = true;
            if (spatial && illustration) {
                ++images;
                // Calibre can point to the containing div or SVG viewport.
                image = node == target || node.startsWith(target + "/");
            }
            const auto assertion = ids.constFind(node);
            if (assertion != ids.cend()) {
                const auto attrs = xml.attributes();
                if (attrs.value("id") == *assertion || attrs.value("xml:id") == *assertion)
                    ++matched;
            }
        };
        const auto characters = [&](const QString &node, int, QStringView run) {
            if (node == target) reached = true;
            // Calibre's node_for_text_offset walks direct text siblings from
            // the target (which can itself be an inline element). Nested
            // content contributes to the passage but not to this UTF-16 count.
            const auto direct = [&] { return QStringView(node).left(node.lastIndexOf('/')) == parent; };
            const bool eligible = calibre ? reached && direct() : node == target;
            if (!spatial && cursor < 0 && eligible) {
                if (remaining <= run.size())
                    cursor = int(text.size() + readingText(run.left(remaining)).size());
                else
                    remaining -= int(run.size());
            }
            text += readingText(run);
        };
        if (!visitBody(data,characters,element) || matched != ids.size() || !reached) return {};
        if (spatial) {
            if (!image || images != 1 || !text.isEmpty()) return {};
            return {{},{},section,0,vertical,true};
        }
        return TextAnchor::at(text,section,cursor);
    }
};
}

TextAnchor epubAnchor(const QString &path, const Publication &book, QString cfi)
{
    if (cfi.size() > 2048 || cfi.contains('^')) return {};
    // Keep package CFIs and Calibre viewer paths distinct, including their
    // offset semantics. Only accept simple element ID assertions.
    static const QRegularExpression prefix(R"(^epubcfi\(/(?:6/(\d+)(?:\[([^\[\]]+)\])?!|(\d+)/2)(/.+)\)$)");
    static const QRegularExpression tail(R"(^((?:/\d+(?:\[[^\[\]]+\])?)+)(?::(\d+)|@(\d+(?:\.\d+)?):(\d+(?:\.\d+)?))?$)");
    const auto head = prefix.match(cfi);
    if (!head.hasMatch()) return {};
    CfiPoint point;
    point.calibre = head.hasCaptured(3);
    const int step = head.captured(point.calibre ? 3 : 1).toInt();
    if (step < 2 || step % 2 || step/2 > book.spine.size()) return {};
    const int raw = step/2 - 1;
    if (head.hasCaptured(2) && head.captured(2) != book.spineIds.value(raw)) return {};
    const int item = point.calibre ? book.calibreOrder.value(raw,raw) : raw;
    const auto match = tail.match(head.captured(4));
    if (!match.hasMatch()) return {};
    const auto steps = match.captured(1).split('/',Qt::SkipEmptyParts);
    int last = 0;
    for (const auto &part : steps) {
        if (last % 2) return {};
        const auto bracket = part.indexOf('[');
        const auto number = part.left(bracket);
        last = number.toInt();
        if (last < 1) return {};
        point.parent = point.target;
        point.target += "/" + number;
        if (bracket >= 0) {
            if (last % 2) return {};
            point.ids.insert(point.target,part.mid(bracket+1,part.size()-bracket-2));
        }
    }
    if (!point.target.startsWith("/4/") && point.target != "/4") return {};
    if (match.hasCaptured(3)) {
        point.spatial = true;
        point.vertical = match.captured(4).toDouble();
        if (last % 2 || match.captured(3).toDouble() > 100 || point.vertical > 100) return {};
    }
    if (point.target == "/4" && !match.hasCaptured(2) && point.ids.isEmpty())
        return {{},{},item+1,0,point.vertical};
    if (!point.spatial) {
        bool ok;
        point.offset = match.captured(2).toInt(&ok);
        if (!ok || (!point.calibre && !(last % 2))) return {};
    }
    Archive archive(zip_open(QFile::encodeName(path),ZIP_RDONLY,nullptr),zip_discard);
    if (!archive) return {};
    const auto resolve = [&](int i) {
        return point.resolve(member(archive.get(),book.spine.at(i)),i+1);
    };
    const auto viewer = resolve(item);
    if (item == raw || point.ids.isEmpty()) return viewer;
    // Some saved positions use package order. Only an asserted path that
    // selects one of the two possible documents can disambiguate them.
    const auto original = resolve(raw);
    if (viewer.section && original.section) return {};
    return viewer.section ? viewer : original;
}

namespace {
QByteArray chapterHash(const QByteArray &data)
{
    return QCryptographicHash::hash(data,QCryptographicHash::Sha256);
}

// Calibre addresses viewer order. A spine edit may move this chapter even
// when its bytes and all of its local DOM steps are unchanged.
QString currentLocator(const QString &path, const Publication &book, const ReadingPosition &saved, bool &compatible)
{
    compatible = saved.spinePath.isEmpty();
    if (saved.spinePath.isEmpty()) return saved.locator;
    const int item = int(book.spine.indexOf(saved.spinePath));
    if (item < 0 || book.spine.lastIndexOf(saved.spinePath) != item) return {};
    Archive archive(zip_open(QFile::encodeName(path),ZIP_RDONLY,nullptr),zip_discard);
    if (!archive) return {};
    const auto data = member(archive.get(),saved.spinePath);
    const int number = int(book.calibreOrder.indexOf(item))+1;
    if (!number || data.isEmpty()) return {};
    compatible = chapterHash(data) == saved.sectionHash;
    if (!compatible) {
        // A changed section invalidates both the DOM path and the cached
        // offset. Require a unique passage before making a new CFI.
        const auto left = readingText(saved.quoteBefore);
        const auto right = readingText(saved.quoteAfter);
        const auto needle = left + right;
        if (needle.size() < 32) return {};
        QString text;
        if (!visitBody(data,[&](const QString &, int, QStringView run) { text += readingText(run); })) return {};
        const auto match = text.indexOf(needle);
        if (match < 0 || text.indexOf(needle,match+1) >= 0) return {};
        return calibrePoint(data,TextAnchor::at(text,number,int(match+left.size())));
    }
    const auto suffix = saved.locator.indexOf('/',9);
    if (suffix < 0 || !saved.locator.startsWith("epubcfi(/")) return {};
    return QString("epubcfi(/%1").arg(2*number) + saved.locator.sliced(suffix);
}

bool writePoint(const QString &copy, Publication book, const QString &cfi, const QString &timestamp, bool allowCreate)
{
    if (cfi.isEmpty() || !QDateTime::fromString(timestamp,Qt::ISODateWithMs).isValid()) return false;
    Archive archive(zip_open(QFile::encodeName(copy),ZIP_CHECKCONS,nullptr),zip_discard);
    if (!archive || zip_name_locate(archive.get(),"META-INF/signatures.xml",0) >= 0) return false;
    const auto index = zip_name_locate(archive.get(),bookmarks,0);
    const auto original = member(archive.get(),bookmarks);
    const auto decoded = annotations(original);
    auto rows = decoded.array();
    int selected = readProgress(rows,book);
    if (selected < 0) {
        // Never discard a mixed legacy file or an unreadable annotation array.
        if (!book.legacyProgress && (!allowCreate || (index >= 0 && !decoded.isArray()))) return false;
        selected = int(rows.size());
        rows.append(QJsonObject{{"type","last-read"},{"pos_type","epubcfi"}});
    }
    auto row = rows.at(selected).toObject();
    row["pos"] = cfi;
    row["timestamp"] = timestamp;
    rows[selected] = row;
    const auto encoded = QJsonDocument(rows).toJson(QJsonDocument::Compact).toBase64();
    QByteArray data = marker;
    for (int i = 0; i < encoded.size(); i += 80) data += '\n' + encoded.mid(i,80);
    if (data.size() > 8*1024*1024) return false;
    if (index < 0) {
        auto *buffer = zip_source_buffer(archive.get(),data.constData(),data.size(),0);
        if (!buffer) return false;
        if (zip_file_add(archive.get(),bookmarks,buffer,0) < 0) {
            zip_source_free(buffer);
            return false;
        }
    } else if (!replaceMember(archive.get(),index,data)) return false;
    if (zip_close(archive.get())) return false;
    archive.release();
    const auto check = readEpub(copy);
    return check.locator == cfi && check.timestamp == timestamp;
}
}

ReadingPosition portablePosition(const QString &path, const TextAnchor &point, const QString &cursor,
                                 const QString &timestamp)
{
    const ReadingPosition local{cursor,timestamp};
    if (point.section < 1 || point.offset < 0) return local;
    const auto book = readEpub(path,false,true);
    const auto href = book.spine.value(point.section-1);
    if (href.isEmpty() || book.spine.count(href) != 1) return local;
    Archive archive(zip_open(QFile::encodeName(path),ZIP_RDONLY,nullptr),zip_discard);
    if (!archive) return local;
    const auto data = member(archive.get(),href);
    auto viewerPoint = point;
    viewerPoint.section = int(book.calibreOrder.indexOf(point.section-1)) + 1;
    if (!viewerPoint.section) return local;
    ReadingPosition saved{{},timestamp,cursor,href,chapterHash(data),"library"};
    saved.locator = calibrePoint(data,viewerPoint,&saved);
    return saved.locator.isEmpty() ? local : saved;
}

TextAnchor savedAnchor(const QString &path, const Publication &book, const ReadingPosition &saved,
                       bool &compatible)
{
    const auto cfi = currentLocator(path,book,saved,compatible);
    return cfi.isEmpty() ? TextAnchor{} : epubAnchor(path,book,cfi);
}

bool updateEpubPosition(const QString &copy, const TextAnchor &point, const QString &timestamp)
{
    const auto saved = portablePosition(copy,point,{},timestamp);
    return writePoint(copy,readEpub(copy,false,true),saved.locator,timestamp,false);
}

bool embedExportPosition(const QString &copy, const ReadingPosition &position)
{
    const auto book = readEpub(copy,false,true);
    bool compatible;
    auto cfi = currentLocator(copy,book,position,compatible);
    if (cfi.startsWith("text-v2:")) {
        // A v2 save may never have been reopened in the new reader.
        const auto parts = cfi.split(':');
        // A positive blank-page displacement needs the rendered chapter to
        // distinguish its illustrated leaves from the following text.
        if (parts.size() != 7 || parts.last().isEmpty() || parts[4] != "0") return false;
        TextAnchor point{{},parts.last(),parts[1].toInt(),parts[2].toInt()};
        cfi = portablePosition(copy,point,{},position.timestamp).locator;
    }
    if (!cfi.startsWith("epubcfi(") || !epubAnchor(copy,book,cfi).section) return false;
    if (book.locator == cfi && book.timestamp == position.timestamp) return true;
    return writePoint(copy,book,cfi,position.timestamp,true);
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

namespace {
// An EPUB may reuse its frontispiece as an interior illustration. A jacket
// change must not silently replace art in other chapters. Check only the
// targeted book and cap the amount of text decompressed for this decision.
bool sharedIllustration(zip_t *zip, const QStringList &spine, const QString &image)
{
    constexpr quint64 documentLimit = 8 * 1024 * 1024;
    quint64 budget = 64 * 1024 * 1024;
    bool used = false;
    for (const auto &chapter : spine) {
        if (chapter.isEmpty() || chapter == image) return true;
        zip_stat_t info;
        if (zip_stat(zip,chapter.toUtf8(),0,&info) || info.size > documentLimit || info.size > budget)
            return true;
        budget -= info.size;
        const auto text = member(zip,chapter);
        if (quint64(text.size()) != info.size) return true;
        QXmlStreamReader xml(text);
        bool found = false;
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement()) continue;
            const auto attrs = xml.attributes();
            for (const auto &attr : attrs) {
                if (attr.name() != u"href" && attr.name() != u"src" && attr.name() != u"data") continue;
                auto url = QUrl(attr.value().toString());
                url.setFragment({});
                if (memberPath(chapter,url.toString()) != image) continue;
                if (found) return true;
                found = true;
                break;
            }
        }
        // Older HTML can use named entities unknown to the XML parser.
        if (xml.hasError() && text.contains(image.section('/',-1).toUtf8())) return true;
        if (found && used) return true;
        used |= found;
    }
    return false;
}
}

EpubCover planEpubCover(const QString &path, const QString &format)
{
    Archive zip(zip_open(QFile::encodeName(path),ZIP_RDONLY | ZIP_CHECKCONS,nullptr),zip_discard);
    auto blocked = [](QString reason) { EpubCover result; result.reason = reason; return result; };
    if (!zip) return blocked("Archive failed consistency checks");
    for (auto name : {"META-INF/signatures.xml","META-INF/encryption.xml","META-INF/rights.xml"})
        if (zip_name_locate(zip.get(),name,ZIP_FL_NOCASE) >= 0)
            return blocked("Signed or protected EPUB");
    const auto count = zip_get_num_entries(zip.get(),0);
    if (count < 0 || count > 50000) return blocked("Unrecognized archive layout");
    for (zip_int64_t i = 0; i < count; ++i) {
        zip_stat_t info;
        if (zip_stat_index(zip.get(),i,0,&info) || info.encryption_method != ZIP_EM_NONE)
            return blocked("Unreadable or encrypted member");
    }

    EpubCover plan;
    QXmlStreamReader container(member(zip.get(),"META-INF/container.xml",256*1024));
    while (!container.atEnd()) {
        container.readNext();
        if (container.isStartElement() && container.name() == u"rootfile") {
            if (!plan.package.isEmpty()) return blocked("Multiple renditions");
            plan.package = container.attributes().value("full-path").toString();
        }
    }
    if (container.hasError() || plan.package.isEmpty() || plan.package != memberPath({},plan.package))
        return blocked("Invalid package path");
    const auto data = member(zip.get(),plan.package);
    QXmlStreamReader xml(data);
    Artwork art;
    bool modern = false;
    int metadata = 0, manifest = 0;
    QSet<QString> ids, paths;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isDTD()) return blocked("Custom document type");
        if (!xml.isStartElement()) continue;
        const auto attrs = xml.attributes();
        if (attrs.hasAttribute("xml:base")) return blocked("Custom resource base");
        const auto name = xml.name();
        if (name == u"package") modern = attrs.value("version").startsWith(u"3");
        if (name == u"metadata") ++metadata;
        if (name == u"manifest") ++manifest;
        const auto id = attrs.value("id").toString();
        if (!id.isEmpty()) {
            if (ids.contains(id)) return blocked("Duplicate package IDs");
            ids.insert(id);
        }
        if (name == u"item") {
            const auto path = memberPath(plan.package,attrs.value("href").toString());
            if (!path.isEmpty() && paths.contains(path)) return blocked("Shared manifest path");
            paths.insert(path);
        }
        art.visit(name,attrs);
    }
    auto item = art.resolve();
    if (xml.hasError() || manifest != 1 || metadata != 1 || art.conflict)
        return blocked("Ambiguous cover declaration");
    if (item.id.isEmpty()) {
        if (art.guide || ids.contains(art.legacy)) return blocked("Ambiguous cover page");
        // Do not guess that the first illustration is the jacket. Adding an
        // image to the manifest leaves spine indexes and text CFIs unchanged.
        plan.add = true;
        plan.format = format;
        item.type = format == "jpg" ? "image/jpeg" : "image/png";
        for (int n = 1; ; ++n) {
            item.id = "library-cover-" + QString::number(n);
            item.href = item.id + "." + format;
            plan.member = memberPath(plan.package,item.href);
            if (!ids.contains(item.id) && !paths.contains(plan.member) &&
                zip_name_locate(zip.get(),plan.member.toUtf8(),ZIP_FL_NOCASE) < 0) break;
        }
    } else {
        plan.member = memberPath(plan.package,item.href);
        const auto suffix = plan.member.section('.',-1).toLower();
        if (item.type == "image/jpeg" && (suffix == "jpg" || suffix == "jpeg")) plan.format = "jpg";
        else if (item.type == "image/png" && suffix == "png") plan.format = "png";
        else return blocked("Unsupported cover format");
        if (plan.member.startsWith("META-INF/",Qt::CaseInsensitive) || plan.member == plan.package)
            return blocked("Invalid cover path");
        if (sharedIllustration(zip.get(),readEpub(path,false,true).spine,plan.member))
            return blocked("Shared or unverifiable illustration");
        plan.add = zip_name_locate(zip.get(),plan.member.toUtf8(),0) < 0;
        if (art.legacy == item.id || (art.legacy.isEmpty() && art.primary == item.id)) return plan;
    }

    // Repair a dangling EPUB 2 meta or add a declaration for a new slot.
    // Keep the original package bytes whenever its declarations already work.
    QXmlStreamReader in(data);
    QXmlStreamWriter out(&plan.updatedPackage);
    while (!in.atEnd()) {
        in.readNext();
        if (in.isStartElement() && in.name() == u"meta" && in.attributes().value("name") == u"cover") {
            in.skipCurrentElement();
            continue;
        }
        if (in.isEndElement() && in.name() == u"metadata") {
            out.writeEmptyElement(in.namespaceUri(),"meta");
            out.writeAttribute("name","cover");
            out.writeAttribute("content",item.id);
        }
        if (in.isEndElement() && in.name() == u"manifest" && !ids.contains(item.id)) {
            out.writeEmptyElement(in.namespaceUri(),"item");
            out.writeAttribute("id",item.id);
            out.writeAttribute("href",item.href);
            out.writeAttribute("media-type",item.type);
            if (modern) out.writeAttribute("properties","cover-image");
        }
        out.writeCurrentToken(in);
    }
    if (in.hasError() || out.hasError()) throw std::runtime_error("Cannot update the EPUB manifest.");
    return plan;
}

void writeEpubCover(const QString &copy, const EpubCover &plan, const QByteArray &bytes)
{
    Archive zip(zip_open(QFile::encodeName(copy),ZIP_CHECKCONS,nullptr),zip_discard);
    if (!zip || plan.member.isEmpty() || !plan.reason.isEmpty() || bytes.isEmpty())
        throw std::runtime_error("No writable EPUB cover slot.");
    const auto name = plan.member.toUtf8();
    auto index = zip_name_locate(zip.get(),name,0);
    if (plan.add) {
        auto *source = zip_source_buffer(zip.get(),bytes.constData(),bytes.size(),0);
        if (!source || (index = zip_file_add(zip.get(),name,source,ZIP_FL_ENC_UTF_8)) < 0) {
            if (source) zip_source_free(source);
            throw std::runtime_error("Cannot add the EPUB cover.");
        }
    } else if (index < 0 || !replaceMember(zip.get(),index,bytes)) {
        throw std::runtime_error("Cannot replace the EPUB cover.");
    }
    if (zip_set_file_compression(zip.get(),index,ZIP_CM_STORE,0) ||
        (!plan.updatedPackage.isEmpty() && !replaceMember(zip.get(),
            zip_name_locate(zip.get(),plan.package.toUtf8(),0),plan.updatedPackage)) ||
        zip_close(zip.get()))
        throw std::runtime_error("Could not save the EPUB cover.");
    zip.release();
    if (readEpub(copy,true).cover != bytes) throw std::runtime_error("The saved EPUB cover did not verify.");
}
