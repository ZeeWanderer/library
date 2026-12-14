#include "readerindex.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>

import library.epub;

namespace {
// Worker-local renderer. Keep the document open between locating a
// passage, drawing the spread and indexing the other chapters.
class Renderer {
public:
    Renderer(const QString &tool, const QStringList &args, const std::atomic_bool &stop,
             const QString &dir = {}) : stopped(stop)
    {
        if (stop) return;
        if (!dir.isEmpty()) process.setWorkingDirectory(dir);
        timer.start();
        process.start(tool,args);
        process.waitForStarted(3000);
    }
    ~Renderer()
    {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
    }

    bool read(QByteArray &out, const QByteArray &command = {}, bool more = false)
    {
        if (stopped || process.state() == QProcess::NotRunning) return false;
        if (!command.isEmpty()) process.write(command);
        if (more) process.write("print('reply-complete')\n");
        else process.closeWriteChannel();
        do {
            process.waitForReadyRead(12);
            out += process.readAllStandardOutput();
            diagnostics += process.readAllStandardError();
            if (stopped || timer.elapsed() > 20000 || out.size() > 32*1024*1024 ||
                diagnostics.size() > 1024*1024) return false;
            if (more) {
                // REPL prompts can arrive separately from the terminator.
                // A book's text is always encoded as a JSON array.
                constexpr auto done = QByteArrayView("reply-complete\n");
                auto tail = QByteArrayView(out);
                if (tail.endsWith("> ")) tail.chop(2);
                if (tail.endsWith(done)) {
                    out.truncate(tail.size()-done.size());
                    return true;
                }
            }
        } while (process.state() != QProcess::NotRunning);
        return !more && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    }

    QByteArray diagnostics;
private:
    QProcess process;
    QElapsedTimer timer;
    const std::atomic_bool &stopped;
};

ReadingIndex parseIndex(const QByteArray &data, const std::atomic_bool &stop, int *chapterBase = nullptr)
{
    ReadingIndex result;
    int count = 0;
    const auto add = [&](int page, int level, const QString &title) {
        if (page > 0 && page <= count && !title.isEmpty())
            result.contents << QVariantMap{{"page",page},{"level",level},{"label",title.left(512)}};
    };
    for (const auto &bytes : data.split('\n')) {
        QByteArrayView line(bytes);
        if (stop) return {};
        while (line.startsWith("> ")) line = line.sliced(2);
        if (line.isEmpty()) continue;
        const auto row = QJsonDocument::fromJson(line.toByteArray()).array();
        if (!count) {
            count = row.at(0).toInt();
            if (chapterBase) *chapterBase = row.at(3).toInt(-1);
            if (count <= 0 || count > 100000) return {};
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
    return result;
}

}

bool runMuPDF(const QString &tool, const QStringList &args, const std::atomic_bool &stop,
              QByteArray &output, QByteArray &diagnostics)
{
    Renderer renderer(tool,args,stop);
    const bool ok = renderer.read(output);
    diagnostics = std::move(renderer.diagnostics);
    return ok;
}

ReadingIndex ReadingIndex::build(const QString &tool, const QString &path, PageLayout layout,
                                 const QStringList &spine, const std::atomic_bool &stop,
                                 const QString &location, QSize raster, const SelectSpread &select, const ShowSpread &show)
{
    // mutool run's readline consumes at most 255 bytes. Keep every data
    // chunk ASCII and harmless as a comment if the interpreter stops reading
    // parameters early. Decode only after reassembling the complete row.
    const QFileInfo book(path);
    const auto parts = location.split(':');
    const int section = parts.size() == 7 && parts.first() == "text-v2" ? parts[1].toInt() : 0;
    const QJsonArray params{book.fileName(),layout.size.width(),layout.size.height(),layout.font,
                            QJsonArray::fromStringList(spine),section};
    const auto dataRow = QJsonDocument(params).toJson(QJsonDocument::Compact).toPercentEncoding();
    QByteArray input(
        "function params(){var a=[],s;while(s=readline())a.push(s.slice(2));return JSON.parse(decodeURIComponent(a.join('')))}\n"
        "function visit(l,v){if(!l||v>16)return;for(var i=0;i<l.length&&o.length<5000;i++){var e=l[i],p=e.uri?d.resolveLink(e.uri):-1;if(p>=0)o.push([p+1,v,e.title]);visit(e.down,v+1)}}\n"
        "var a=params(),d=Document.openDocument(a[0]);d.layout(a[1],a[2],a[3]);var o=[];\n");
    for (qsizetype i=0; i<dataRow.size(); i+=240)
        input.append("//").append(dataRow.mid(i,240)).append('\n');
    input += "\nfunction resolve(i){try{return d.resolveLink(a[4][i])}catch(e){return -1}}\n"
             "function rows(lo,hi){for(var i=lo;i<hi;i++)print(JSON.stringify([d.loadPage(i).toStructuredText().asText()]))}\n";
    const QByteArray full =
        "var n=d.countPages(),s=[];try{visit(d.loadOutline(),0)}catch(e){} void 0;\n"
        "for(var j=0;j<a[4].length;j++)s.push(resolve(j)+1);print(JSON.stringify([n,o,s]));\n"
        "if(n>0&&n<=100000)rows(0,n)\n";
    QByteArray data;
    const auto stdbuf = QStandardPaths::findExecutable("stdbuf");
    if (stdbuf.isEmpty()) {
        Renderer renderer(tool,{"run"},stop,book.absolutePath());
        if (!renderer.read(data,input+full)) return {};
        return parseIndex(data,stop);
    }

    Renderer renderer(stdbuf,{"-o0",tool,"run"},stop,book.absolutePath());
    // The reply to each command is consumed before the next is sent. Layout
    // is lazy in MuPDF. Even asking for countPages() would lay out the whole
    // book, so defer counting and outline links until after the visible pair.
    const auto exchange = [&](const QByteArray &command, bool more = true) {
        data.clear();
        const auto request = input+command;
        input.clear();
        return renderer.read(data,request,more);
    };
    const auto paint = [&](int page, int end, bool early) {
        const int first = page - (page-1)%2;
        // Numeric bounds only. A fixed layout can mix page sizes.
        const auto draw = QStringLiteral(
            "var w=%1,h=%2;for(var i=%3;i<%4;i++){var p=d.loadPage(i),r=p.getBounds(),"
            "z=Math.min(w/(r[2]-r[0]),h/(r[3]-r[1]));"
            "p.toPixmap([z,0,0,z,0,0],ColorSpace.DeviceRGB,true).asPAM().save('/dev/stdout')}\n")
            .arg(raster.width()).arg(raster.height()).arg(first-1).arg(std::min(first+1,end)).toLatin1();
        if (!exchange(draw,early)) return;
        while (data.startsWith("> ")) data.remove(0,2);
        show(data,page,early);
    };

    // Resolve the local offset against one spine document. The first page
    // number accounts for preceding chapters and determines spread parity.
    // Never use a guessed page, or publish a partial index to search/marks.
    int preview = 0;
    if (location.isEmpty()) {
        preview = 1;
    } else if (section > 0 && section <= spine.size()) {
        const QByteArray chapter =
            "var k=a[5]-1,lo=resolve(k),hi=k+1<a[4].length?resolve(k+1):d.countPages();\n"
            "if(lo>=0&&hi>lo&&hi<=100000){print(JSON.stringify([hi-lo,[],[],lo]));rows(lo,hi)}\n";
        if (!exchange(chapter)) return {};
        int base = -1;
        const auto local = parseIndex(data,stop,&base);
        if (base >= 0 && !local.pages.isEmpty()) {
            const auto cursor = QString("text-v1:%1:%2:1:%3").arg(parts[2],parts[4],parts[6]);
            preview = base+local.pageAt(cursor);
        }
    }
    if (preview) paint(preview,100000,true);
    if (!exchange(full,!preview)) return {};
    ReadingIndex index = parseIndex(data,stop);
    if (!preview && !index.pages.isEmpty() && !stop)
        paint(select(index),index.pages.size(),false);
    return index;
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

QVariantList ReadingIndex::search(const QString &term) const
{
    QVariantList results;
    const auto needle = term.simplified().left(128);
    if (needle.isEmpty()) return results;
    const int page = needle.toInt();
    if (page > 0 && page <= pages.size())
        results << QVariantMap{{"label","Page "+needle},{"page",page}};
    for (int i=0; i<pages.size() && results.size()<100; ++i) {
        auto line = pages[i].simplified();
        const auto length = line.size();
        // A font or viewport change can split a phrase between two leaves.
        // Return its starting page once, without joining different chapters.
        if (length && i+1 < pages.size() &&
            !std::binary_search(spinePages.cbegin(),spinePages.cend(),i+2))
            line += ' ' + pages[i+1].simplified().left(needle.size());
        const auto at = line.indexOf(needle,0,Qt::CaseInsensitive);
        if (at < 0 || at >= length) continue;
        const auto start = std::max<qsizetype>(0,at-26);
        const int offset = readingText(QStringView(line).left(at)).size();
        results << QVariantMap{{"label",(start ? "…" : "") + line.mid(start,125)},{"page",i+1},
                               {"location",location(i+1,offset)}};
    }
    return results;
}
