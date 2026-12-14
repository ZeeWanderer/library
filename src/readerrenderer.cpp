#include "readerrenderer.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <QtEndian>
#include <algorithm>

namespace {
// Closing a view only requests cancellation. Join the process worker during
// application teardown, after QML has released the document.
class RenderThread final : public QThread {
public:
    using QThread::QThread;
    ~RenderThread() override { quit(); wait(); }
};

// Oversample ordinary leaves. Bound the pair's RGBA transfer and the
// decoded neighborhood on large and very wide displays.
constexpr QSize rasterLimit{1536,2048};

QSize rasterSize(const PageLayout &layout)
{
    return (layout.size*2).boundedTo(rasterLimit);
}

// mutool emits a sequence of PNGs to stdout. Walk chunk lengths rather than
// looking for byte patterns that can occur inside compressed illustrations.
QImage takePage(QByteArrayView &data)
{
    if (!data.startsWith("\x89PNG\r\n\x1a\n")) return {};
    qsizetype pos = 8;
    while (data.size() - pos >= 12) {
        const auto length = qFromBigEndian<quint32>(data.data() + pos);
        if (length > data.size() - pos - 12) return {};
        const auto type = data.sliced(pos + 4,4);
        pos += 12 + length;
        if (type == "IEND") {
            const auto result = QImage::fromData(data.first(pos),"PNG");
            data = data.sliced(pos);
            return result;
        }
    }
    return {};
}

// The interactive renderer sends uncompressed RGBA. Compressing the
// visible pair as PNG before decoding it again costs more than painting it.
QImage takePixmap(QByteArrayView &data)
{
    const auto end = data.first(std::min<qsizetype>(data.size(),256)).indexOf("ENDHDR\n");
    if (end < 0) return {};
    const auto header = data.first(end).toByteArray().split('\n');
    if (header.size() < 6 || header[0] != "P7" || !header[1].startsWith("WIDTH ") ||
        !header[2].startsWith("HEIGHT ") || header[3] != "DEPTH 4" ||
        header[4] != "MAXVAL 255" || header[5] != "TUPLTYPE RGB_ALPHA") return {};
    const int width = header[1].mid(6).toInt();
    const int height = header[2].mid(7).toInt();
    if (width <= 0 || height <= 0 || width > rasterLimit.width()+2 ||
        height > rasterLimit.height()+2) return {};
    data = data.sliced(end+7);
    const int bytes = width*height*4;
    if (data.size() < bytes) return {};
    QImage image(reinterpret_cast<const uchar *>(data.data()),width,height,width*4,QImage::Format_RGBA8888);
    data = data.sliced(bytes);
    return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

}

class ReaderRenderer::Process {
public:
    Process(const QString &tool, const QStringList &args, const QString &dir = {})
    {
        if (!dir.isEmpty()) process.setWorkingDirectory(dir);
        process.start(tool,args);
        process.waitForStarted(3000);
    }
    ~Process()
    {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
    }

    bool read(QByteArray &out, const std::atomic_bool &stopped, const QByteArray &command = {}, bool more = false)
    {
        QElapsedTimer timer;
        timer.start();
        diagnostics.clear();
        if (stopped || process.state() == QProcess::NotRunning) return false;
        if (!command.isEmpty()) process.write(command);
        // A binary raster may contain any fixed delimiter, including at
        // the end of a partial pipe read. Use a fresh marker per command.
        const auto marker = more ? QUuid::createUuid().toByteArray(QUuid::Id128) : QByteArray{};
        if (more) process.write("print('"+marker+"')\n");
        else process.closeWriteChannel();
        do {
            process.waitForReadyRead(12);
            out += process.readAllStandardOutput();
            diagnostics += process.readAllStandardError();
            if (stopped || timer.elapsed() > 20000 || out.size() > 32*1024*1024 ||
                diagnostics.size() > 1024*1024) return false;
            if (more) {
                // REPL prompts can arrive separately from the terminator.
                auto tail = QByteArrayView(out);
                if (tail.endsWith("> ")) tail.chop(2);
                if (tail.endsWith('\n') && tail.chopped(1).endsWith(marker)) {
                    out.truncate(tail.size()-marker.size()-1);
                    return true;
                }
            }
        } while (process.state() != QProcess::NotRunning);
        return !more && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    }

    QByteArray diagnostics;
private:
    QProcess process;
};

ReaderRenderer *ReaderRenderer::create()
{
    auto *thread = new RenderThread(qApp);
    thread->setObjectName("ReaderRenderer");
    auto *worker = new ReaderRenderer;
    worker->moveToThread(thread);
    connect(thread,&QThread::finished,worker,&QObject::deleteLater);
    connect(thread,&QThread::finished,thread,&QObject::deleteLater);
    thread->start();
    return worker;
}

ReaderRenderer::~ReaderRenderer() = default;

static QByteArray documentScript(const QFileInfo &book, PageLayout layout,
                                 const QStringList &spine = {}, int section = 0)
{
    // mutool run's readline consumes at most 255 bytes. Keep every data
    // chunk ASCII and harmless as a comment if the interpreter stops reading
    // parameters early. Decode only after reassembling the complete row.
    const QJsonArray params{book.fileName(),layout.size.width(),layout.size.height(),layout.font,
                            QJsonArray::fromStringList(spine),section};
    const auto dataRow = QJsonDocument(params).toJson(QJsonDocument::Compact).toPercentEncoding();
    QByteArray input(
        "function params(){var a=[],s;while(s=readline())a.push(s.slice(2));return JSON.parse(decodeURIComponent(a.join('')))}\n"
        "function visit(l,v){if(!l||v>16)return;for(var i=0;i<l.length&&o.length<5000;i++){var e=l[i],p=e.uri?d.resolveLink(e.uri):-1;if(p>=0)o.push([p+1,v,e.title]);visit(e.down,v+1)}}\n"
        "var a=params(),d=Document.openDocument(a[0]);d.layout(a[1],a[2],a[3]);var o=[];\n");
    for (qsizetype i=0; i<dataRow.size(); i+=240)
        input.append("//").append(dataRow.mid(i,240)).append('\n');
    // Without explicit collection, native page and pixmap buffers survive
    // many more requests than needed. Collect at bounded intervals.
    input += "\nfunction collect(){if(typeof gc=='function')gc()}\n"
             "function resolve(i){try{return d.resolveLink(a[4][i])}catch(e){return -1}}\n"
             "function rows(lo,hi){for(var i=lo;i<hi;i++){print(JSON.stringify([d.loadPage(i).toStructuredText().asText()]));if(i%32==31)collect()}collect()}\n";
    return input;
}

void ReaderRenderer::startStream()
{
    stream = std::make_unique<Process>(stdbuf,QStringList{"-o0",executable,"run"},source.absolutePath());
}

ReadingIndex ReaderRenderer::open(const QString &tool, const QString &path, PageLayout layout,
                                 const QStringList &spine, const std::atomic_bool &stop,
                                 const QString &location, const Preview &preview)
{
    stream.reset();
    if (stop) return {};
    const QFileInfo book(path);
    const auto parts = location.split(':');
    const int section = parts.size() == 7 && parts.first() == "text-v2" ? parts[1].toInt() : 0;
    auto input = documentScript(book,layout,spine,section);
    const QByteArray full =
        "var n=d.countPages(),s=[];try{visit(d.loadOutline(),0)}catch(e){} void 0;\n"
        "for(var j=0;j<a[4].length;j++)s.push(resolve(j)+1);print(JSON.stringify([n,o,s]));\n"
        "if(n>0&&n<=100000)rows(0,n)\n";
    QByteArray data;
    stdbuf = QStandardPaths::findExecutable("stdbuf");
    executable = tool;
    if (stdbuf.isEmpty()) {
        Process process(tool,{"run"},book.absolutePath());
        if (!process.read(data,stop,input+full)) return {};
        return ReadingIndex::parse(data,stop);
    }

    source = book;
    // Cache file metadata before opening. Do not keep serving a stale
    // document after the file on disk has been replaced.
    source.stat();
    format = layout;
    startStream();
    const auto exchange = [&](const QByteArray &command) {
        data.clear();
        const auto request = input+command;
        input.clear();
        if (stream->read(data,stop,request,true)) return true;
        stream.reset();
        return false;
    };

    // MuPDF lays out the book lazily. Resolve the visible section before
    // countPages() or the outline forces pagination of every chapter.
    int page = 0;
    if (location.isEmpty()) {
        page = 1;
    } else if (section > 0 && section <= spine.size()) {
        const QByteArray chapter =
            "var k=a[5]-1,lo=resolve(k),hi=k+1<a[4].length?resolve(k+1):d.countPages();\n"
            "if(lo>=0&&hi>lo&&hi<=100000){print(JSON.stringify([hi-lo,[],[],lo]));rows(lo,hi)}\n";
        if (!exchange(chapter)) return {};
        int base = -1;
        const auto local = ReadingIndex::parse(data,stop,&base);
        if (base >= 0 && !local.pages.isEmpty()) {
            const auto cursor = QString("text-v1:%1:%2:1:%3").arg(parts[2],parts[4],parts[6]);
            page = base+local.pageAt(cursor);
        }
    }
    if (page) {
        if (!input.isEmpty() && !exchange({})) return {};
        const int first = page - (page-1)%2;
        const auto pages = paint({first,first+1},layout,stop);
        if (!pages.isEmpty()) preview(page,pages);
        if (!stream) return {};
    }
    if (!exchange(full)) return {};
    auto index = ReadingIndex::parse(data,stop);
    if (index.pages.isEmpty() || stdbuf.isEmpty()) stream.reset();
    return index;
}

ReaderRenderer::Pages ReaderRenderer::paint(const QList<int> &numbers, PageLayout layout,
                                             const std::atomic_bool &stop)
{
    if (stdbuf.isEmpty() || stop || numbers.isEmpty()) return {};
    const QFileInfo current(source.filePath());
    if (!current.isFile() || current.size() != source.size() ||
        current.metadataChangeTime() != source.metadataChangeTime()) {
        stream.reset();
        stdbuf.clear();
        return {};
    }
    // A cached fullscreen/windowed index can outlive its active layout.
    // Relayout before painting, without rebuilding the search index.
    QByteArray setup;
    if (!stream) {
        // An interrupted reflow can return to a cached index. Reopen
        // just its document, without parsing the outline or text again.
        startStream();
        setup = documentScript(source,layout);
    } else if (layout != format) {
        setup = QString("d.layout(%1,%2,%3);").arg(layout.size.width())
            .arg(layout.size.height()).arg(layout.font).toLatin1();
    }
    const auto raster = rasterSize(layout);
    QJsonArray ids;
    for (int page : numbers) ids.append(page-1);
    const auto command = QStringLiteral(
        "(function(ids,w,h){for(var j=0;j<ids.length;j++){var p=d.loadPage(ids[j]),r=p.getBounds(),"
        "z=Math.min(w/(r[2]-r[0]),h/(r[3]-r[1]));"
        "p.toPixmap([z,0,0,z,0,0],ColorSpace.DeviceRGB,true).asPAM().save('/dev/stdout')}})"
        "(%1,%2,%3);collect()\n").arg(QString::fromLatin1(QJsonDocument(ids).toJson(QJsonDocument::Compact)))
        .arg(raster.width()).arg(raster.height()).toLatin1();
    QByteArray data;
    if (!stream->read(data,stop,setup+command,true)) {
        stream.reset();
        return {};
    }
    format = layout;
    QByteArrayView bytes(data);
    while (bytes.startsWith("> ")) bytes = bytes.sliced(2);
    Pages pages;
    for (int number : numbers) {
        auto image = takePixmap(bytes);
        if (image.isNull()) {
            // Older versions may have no PAM scripting API. Preserve
            // the open process for indexing, then use draw for rasters.
            if (pages.isEmpty()) stdbuf.clear();
            return {};
        }
        pages.insert(number,std::move(image));
    }
    return pages;
}

// Compatibility path for a missing script API, a closed stream, or a
// restored layout whose index outlived the interactive renderer.
ReaderRenderer::Pages ReaderRenderer::draw(const QString &tool, const QString &path, PageLayout layout,
                                           const QList<int> &requested, const std::atomic_bool &stop, int &total)
{
    if (stop) return {};
    QStringList range;
    for (int number : requested) range << QString::number(number);
    QByteArray output;
    const bool fallback = requested.isEmpty();
    const QStringList args{"draw","-a","-N","-W",QString::number(layout.size.width()),
        "-H",QString::number(layout.size.height()),"-S",QString::number(layout.font),
        "-o","-","-F","png","-c","rgba","-w",QString::number(rasterSize(layout).width()),
        "-h",QString::number(rasterSize(layout).height()),path,
        fallback ? QString("1,2,N") : range.join(',')};
    Process process(tool,args);
    if (!process.read(output,stop)) return {};

    // Require a page report for every raster. Never silently accept a
    // clamped page number if the source was replaced between batches.
    const auto prefix = "page " + QFile::encodeName(path) + " ";
    QList<int> numbers;
    for (const auto &line : process.diagnostics.split('\n')) {
        if (line.startsWith(prefix)) numbers << line.mid(prefix.size()).trimmed().toInt();
    }
    if (fallback) {
        if (numbers.size() != 3 || numbers[0] != 1 || numbers[2] < 1 ||
            numbers[1] != std::min(2,numbers[2])) return {};
        total = numbers.last();
        if (total > 100000) return {};
    } else if (numbers != requested) return {};
    Pages pages;
    QByteArrayView data(output);
    for (int n : numbers) {
        auto page = takePage(data);
        if (page.isNull()) return {};
        pages.insert(n,page.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
    }
    return pages;
}
