#include "readerindex.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

import library.epub;

ReadingIndex ReadingIndex::parse(const QByteArray &data, const std::atomic_bool &stop, int *chapterBase)
{
    ReadingIndex result;
    int count = 0;
    const auto add = [&](int page, int level, const QString &title) {
        if (page > 0 && page <= count && !title.isEmpty())
            result.contents << QVariantMap{{"page",page},{"level",level},{"label",title.left(512)}};
    };
    QByteArrayView remaining(data);
    while (!remaining.isEmpty()) {
        const auto end = remaining.indexOf('\n');
        auto line = end < 0 ? remaining : remaining.first(end);
        remaining = end < 0 ? QByteArrayView{} : remaining.sliced(end+1);
        if (stop) return {};
        while (line.startsWith("> ")) line = line.sliced(2);
        if (line.isEmpty()) continue;
        const auto row = QJsonDocument::fromJson(line.toByteArray()).array();
        if (!count) {
            count = row.at(0).toInt();
            if (chapterBase) *chapterBase = row.at(3).toInt(-1);
            if (count <= 0 || count > 100000) return {};
            result.pages.reserve(count);
            result.starts.reserve(count);
            // Some engines skip spine items or cannot resolve their links.
            // Never assign an ambiguous section number to a saved location.
            for (const auto &value : row.at(2).toArray()) {
                const int page = value.toInt();
                if (page < 1 || page > count || (!result.spinePages.isEmpty() && page <= result.spinePages.last())) {
                    result.spinePages.clear();
                    break;
                }
                result.spinePages << page;
            }
            for (const auto &value : row.at(1).toArray()) {
                const auto item = value.toArray();
                add(item.at(0).toInt(),item.at(1).toInt(),item.at(2).toString().simplified());
            }
        } else {
            if (!row.at(0).isString() || result.pages.size() >= count) return {};
            result.starts << int(result.text.size());
            result.pages << row.at(0).toString();
            result.text += readingText(result.pages.last());
        }
    }
    if (result.pages.size() != count) return {};
    // Keep the line breaks until fallback headings have been extracted.
    if (result.contents.isEmpty()) {
        // Books without navigation can still have recognizable headings.
        static const QRegularExpression chapter(
            R"(^(chapter|part|book|prologue|epilogue|index|глава|розділ|часть|частина)\b)",
            QRegularExpression::CaseInsensitiveOption|QRegularExpression::UseUnicodePropertiesOption);
        for (int i=0; i<count; ++i) {
            const auto heading = result.pages[i].trimmed().section('\n',0,0).simplified();
            if (heading.size() < 96 && chapter.match(heading).hasMatch()) add(i+1,0,heading);
        }
        if (result.contents.isEmpty()) add(1,0,"Beginning");
    }
    for (auto &page : result.pages) page = std::move(page).simplified();
    return result;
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

int ReadingIndex::pageAt(const QString &location) const
{
    if (location.startsWith("mupdf-v1:")) return location.sliced(9).toInt();
    const bool scoped = location.startsWith("text-v2:");
    if (starts.isEmpty() || (!scoped && !location.startsWith("text-v1:"))) return 0;
    const auto parts = location.split(':');
    if (parts.size() != (scoped ? 7 : 5)) return 0;
    const int section = scoped ? parts[1].toInt() : 0;
    const bool resolved = section > 0 && section <= spinePages.size();
    const int first = resolved ? spinePages[section-1] : 1;
    const int last = resolved ? spinePages.value(section,starts.size()+1)-1 : starts.size();
    const int base = starts[first-1];
    if (text.isEmpty() && !resolved) return parts[parts.size()-2].toInt();
    const auto range = sectionText(section);
    int offset = std::clamp(parts[resolved ? 2 : scoped ? 3 : 1].toInt(),0,int(range.size()));
    const auto &context = parts.last();
    if (!context.isEmpty() && range.mid(offset,context.size()) != context) {
        const auto match = range.indexOf(context);
        if (match >= 0 && range.indexOf(context,match+1) < 0) offset = int(match);
    }
    const int blank = std::clamp(parts[parts.size()-3].toInt(),0,last-first);
    return std::max(first,std::min(last,pageFor(base+offset))-blank);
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
