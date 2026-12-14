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

ReadingIndex parseIndex(const QByteArray &data, const std::atomic_bool &stop)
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
                                 int section, QSize raster, const SelectSpread &select, const ShowSpread &show)
{
    // mutool run's readline consumes at most 255 bytes. Keep every data
    // chunk ASCII and harmless as a comment if the interpreter stops reading
    // parameters early. Decode only after reassembling the complete row.
    const QFileInfo book(path);
    const QJsonArray params{book.fileName(),layout.size.width(),layout.size.height(),layout.font,
                            QJsonArray::fromStringList(spine),section};
    const auto dataRow = QJsonDocument(params).toJson(QJsonDocument::Compact).toPercentEncoding();
    QByteArray input(
        "function params(){var a=[],s;while(s=readline())a.push(s.slice(2));return JSON.parse(decodeURIComponent(a.join('')))}\n"
        "function visit(l,v){if(!l||v>16)return;for(var i=0;i<l.length&&o.length<5000;i++){var e=l[i],p=e.uri?d.resolveLink(e.uri):-1;if(p>=0)o.push([p+1,v,e.title]);visit(e.down,v+1)}}\n"
        "var a=params(),d=Document.openDocument(a[0]);d.layout(a[1],a[2],a[3]);var n=d.countPages(),o=[];\n");
    for (qsizetype i=0; i<dataRow.size(); i+=240)
        input.append("//").append(dataRow.mid(i,240)).append('\n');
    input += "\ntry{visit(d.loadOutline(),0)}catch(e){} var s=[];\n"
          // Keep void 0 on this line. The REPL echoes the last push's return
          // value otherwise, which would be mistaken for the page header.
          "for(var j=0;j<a[4].length;j++){try{s.push(d.resolveLink(a[4][j])+1)}catch(e){s.push(0)}} "
          "var k=a[5]-1,lo=s[k]-1,hi=k+1<s.length?s[k+1]-1:n;void 0;\n"
          "function rows(local){print(JSON.stringify([n,o,s]));if(n>0&&n<=100000)for(var i=0;i<n;i++)"
          "print(JSON.stringify([local&&(i<lo||i>=hi)?'':d.loadPage(i).toStructuredText().asText()]))}\n";
    QByteArray data;
    const auto stdbuf = QStandardPaths::findExecutable("stdbuf");
    if (stdbuf.isEmpty()) {
        Renderer renderer(tool,{"run"},stop,book.absolutePath());
        if (!renderer.read(data,input+"rows(false)\n")) return {};
        return parseIndex(data,stop);
    }

    // A section-local cursor needs only that chapter's text. Its absolute
    // page number already follows from the spine boundaries. Don't make the
    // reader wait for search text from hundreds of unrelated chapters.
    Renderer renderer(stdbuf,{"-o0",tool,"run"},stop,book.absolutePath());
    const bool local = section > 0 && section <= spine.size() && spine.size() > 1;
    if (!renderer.read(data,input+(local ? "rows(true)\n" : "rows(false)\n"),true)) return {};
    ReadingIndex index = parseIndex(data,stop);
    if (index.pages.isEmpty() || stop) return {};
    if (!local || index.spinePages.size() == spine.size()) {
        const int first = select(index);
        const int end = std::min(first+1,int(index.pages.size()));
        // Only validated integers enter this command. Get each page's
        // actual bounds, including fixed-layout books with mixed page sizes.
        const auto draw = QStringLiteral(
            "var w=%1,h=%2;for(var i=%3;i<%4;i++){var p=d.loadPage(i),r=p.getBounds(),"
            "z=Math.min(w/(r[2]-r[0]),h/(r[3]-r[1]));"
            "p.toPixmap([z,0,0,z,0,0],ColorSpace.DeviceRGB,true).asPNG().save('/dev/stdout')}\n")
            .arg(raster.width()).arg(raster.height()).arg(first-1).arg(end).toLatin1();
        data.clear();
        if (first > 0 && first <= end && renderer.read(data,draw,local)) {
            while (data.startsWith("> ")) data.remove(0,2);
            show(data,local);
        }
    }
    if (!local) return index;
    // Only the complete index may back navigation, marks and persistence.
    data.clear();
    if (!renderer.read(data,"rows(false)\n")) return {};
    return parseIndex(data,stop);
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
        const auto line = pages[i].simplified();
        const auto at = line.indexOf(needle,0,Qt::CaseInsensitive);
        if (at < 0) continue;
        const auto start = std::max<qsizetype>(0,at-26);
        const int offset = readingText(QStringView(line).left(at)).size();
        results << QVariantMap{{"label",(start ? "…" : "") + line.mid(start,125)},{"page",i+1},
                               {"location",location(i+1,offset)}};
    }
    return results;
}
