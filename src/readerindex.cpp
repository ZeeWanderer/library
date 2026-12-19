module;

#include <QRegularExpression>
#include <QStringList>
#include <QStringDecoder>
#include <QVariantList>
#include <algorithm>
#include <atomic>
#include <stop_token>
#include <utility>

module library.rendering;
import library.epub;

void ReadingIndex::finish(const std::atomic_bool &stop)
{
    // Only unambiguous spine links can identify section-relative cursors.
    const int count = int(pages.size());
    int previous = 0;
    for (int page : std::as_const(spinePages)) {
        if (page <= previous || page > count) {
            spinePages.clear();
            break;
        }
        previous = page;
    }
    starts.reserve(count);
    for (const auto &page : std::as_const(pages)) {
        if (stop) return;
        starts << int(text.size());
        text += readingText(page);
    }
    // Keep the line breaks until fallback headings have been extracted.
    if (contents.isEmpty()) {
        const auto add = [&](int page, const QString &title) {
            contents << QVariantMap{{"page",page},{"level",0},{"label",title}};
        };
        static const QRegularExpression chapter(
            R"(^(chapter|part|book|prologue|epilogue|index|глава|розділ|часть|частина)\b)",
            QRegularExpression::CaseInsensitiveOption|QRegularExpression::UseUnicodePropertiesOption);
        for (int i=0; i<count; ++i) {
            const auto heading = pages[i].trimmed().section('\n',0,0).simplified();
            if (heading.size() < 96 && chapter.match(heading).hasMatch()) add(i+1,heading);
        }
        if (contents.isEmpty()) add(1,"Beginning");
    }
    for (auto &page : pages) page = std::move(page).simplified();
}

int ReadingIndex::pageFor(int offset) const
{
    return int(std::upper_bound(starts.cbegin(),starts.cend(),offset)-starts.cbegin());
}

QStringView ReadingIndex::sectionText(int section) const
{
    if (section < 1 || section > spinePages.size()) return text;
    const int begin = starts[spinePages[section-1]-1];
    const int end = section == spinePages.size() ? text.size() : starts[spinePages[section]-1];
    return QStringView(text).sliced(begin,end-begin);
}

QString ReadingIndex::location(int page, int offset) const
{
    if (page < 1 || page > starts.size()) return {};
    const int start = std::clamp(starts[page-1]+offset,0,int(text.size()));
    const int section = int(std::upper_bound(spinePages.cbegin(),spinePages.cend(),page)-spinePages.cbegin());
    const int last = spinePages.value(section,starts.size()+1)-1;
    const int end = starts.value(last,text.size());
    // Disambiguate consecutive plates, which may have no text of their own.
    const int blank = std::min(last,pageFor(start)) - page;
    const auto context = text.mid(start,std::clamp(end-start,0,48));
    if (section) {
        const int local = start-starts[spinePages[section-1]-1];
        return QString("text-v2:%1:%2:%3:%4:%5:%6")
            .arg(section).arg(local).arg(start).arg(blank).arg(page).arg(context);
    }
    return QString("text-v1:%1:%2:%3:%4").arg(start).arg(blank).arg(page).arg(context);
}

// A cursor saved with the previous decoder can contain letters produced
// by interpreting UTF-8 punctuation as Windows-1252. Reproduce that reading
// only to locate an exact, unique passage in the newly rendered section.
static int legacyPassage(const QStringList &pages, int first, int last, QStringView context)
{
    if (context.size() < 16 || last > pages.size() ||
        std::ranges::all_of(context,[](QChar c) { return c.unicode() < 128; })) return -1;
    QStringDecoder decoder("windows-1252");
    if (!decoder.isValid()) return -1;
    QByteArray bytes;
    for (int i = first-1; i < last; ++i)
        bytes += pages.at(i).toUtf8();
    const QString decoded = decoder(bytes);
    if (decoded.size() != bytes.size()) return -1;
    const auto legacy = readingText(decoded);
    auto match = legacy.indexOf(context);
    if (match < 0 || legacy.indexOf(context,match+1) >= 0) return -1;

    // Each old code unit corresponds to one byte of the real UTF-8 text.
    for (qsizetype i = 0; i < decoded.size(); ++i) {
        if (decoded[i].isLetterOrNumber() && match-- == 0)
            return int(readingText(QString::fromUtf8(bytes.constData(),i)).size());
    }
    return -1;
}

int ReadingIndex::pageAt(const QString &location, QString *resolvedCursor, bool verify) const
{
    if (location.startsWith("mupdf-v1:")) return location.sliced(9).toInt();
    const bool scoped = location.startsWith("text-v2:");
    if (starts.isEmpty() || (!scoped && !location.startsWith("text-v1:"))) return 0;
    const auto parts = location.split(':');
    if (parts.size() != (scoped ? 7 : 5)) return 0;
    const int section = scoped ? parts[1].toInt() : 0;
    const bool resolved = section > 0 && section <= spinePages.size();
    if (verify && scoped && !resolved) return 0;
    const int first = resolved ? spinePages[section-1] : 1;
    const int last = resolved ? spinePages.value(section,starts.size()+1)-1 : starts.size();
    const int base = starts[first-1];
    if (text.isEmpty() && !resolved) return parts[parts.size()-2].toInt();
    const auto range = sectionText(section);
    bool valid;
    const int requested = parts[resolved ? 2 : scoped ? 3 : 1].toInt(&valid);
    if (verify && (!valid || requested < 0 || (parts.last().isEmpty() && requested != range.size()))) return 0;
    int offset = std::clamp(requested,0,int(range.size()));
    const auto &context = parts.last();
    bool relocated = false;
    if (!context.isEmpty() && range.mid(offset,context.size()) != context) {
        const auto match = range.indexOf(context);
        const auto recovered = match < 0 ? legacyPassage(pages,first,last,context)
                             : range.indexOf(context,match+1) < 0 ? int(match) : -1;
        if (recovered >= 0) {
            offset = recovered;
            relocated = true;
        } else if (verify) return 0;
    }
    const int blank = std::clamp(parts[parts.size()-3].toInt(),0,last-first);
    const int page = std::max(first,std::min(last,pageFor(base+offset))-blank);
    if (resolvedCursor)
        *resolvedCursor = relocated ? this->location(page,base+offset-starts[page-1]) : location;
    return page;
}

QVariantList ReadingIndex::search(const QString &term, std::stop_token stop) const
{
    QVariantList results;
    const auto needle = term.simplified().left(128);
    if (needle.isEmpty()) return results;
    const int page = needle.toInt();
    if (page > 0 && page <= pages.size())
        results << QVariantMap{{"label","Page "+needle},{"page",page}};
    for (int i=0; i<pages.size() && results.size()<100; ++i) {
        if (stop.stop_requested()) return {};
        auto line = pages[i];
        const auto length = line.size();
        // A font or viewport change can split a phrase between two leaves.
        // Return its starting page once, without joining different chapters.
        if (length && needle.contains(' ') && i+1 < pages.size() &&
            !std::binary_search(spinePages.cbegin(),spinePages.cend(),i+2))
            line += ' ' + pages[i+1].left(needle.size());
        const auto at = line.indexOf(needle,0,Qt::CaseInsensitive);
        if (at < 0 || at >= length) continue;
        const auto start = std::max<qsizetype>(0,at-26);
        const int offset = readingText(QStringView(line).left(at)).size();
        results << QVariantMap{{"label",(start ? "…" : "") + line.mid(start,125)},{"page",i+1},
                               {"location",location(i+1,offset)}};
    }
    return results;
}
