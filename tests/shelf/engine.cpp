#include "../epub_fixture.h"

#include <QBuffer>
#include <QColorSpace>
#include <QImage>
#include <QTemporaryDir>
#include <atomic>

import library.rendering;

class EngineTest final : public QObject {
    Q_OBJECT

    static void publication(const QString &path, const QByteArray &body, const QByteArray &image = {})
    {
        QList<QPair<QByteArray,QByteArray>> entries{
            {"mimetype","application/epub+zip"},
            {"META-INF/container.xml",
             "<container version='1.0' xmlns='urn:oasis:names:tc:opendocument:xmlns:container'>"
             "<rootfiles><rootfile full-path='book.opf' media-type='application/oebps-package+xml'/></rootfiles></container>"},
            {"page.xhtml",
             "<html lang='en' xml:lang='en' xmlns='http://www.w3.org/1999/xhtml'>"
             "<head><title>Test</title></head><body>" + body + "</body></html>"}};
        QByteArray manifest = "<item id='c' href='page.xhtml' media-type='application/xhtml+xml'/>";
        if (!image.isEmpty()) {
            manifest += "<item id='p' href='color.png' media-type='image/png'/>";
            entries.append({"color.png",image});
        }
        entries.append({"book.opf",
            "<package version='2.0' unique-identifier='id' xmlns='http://www.idpf.org/2007/opf'>"
            "<metadata xmlns:dc='http://purl.org/dc/elements/1.1/'>"
            "<dc:identifier id='id'>test</dc:identifier><dc:title>Test</dc:title><dc:language>en</dc:language>"
            "</metadata><manifest>" + manifest + "</manifest><spine><itemref idref='c'/></spine></package>"});
        writeEpub(path,entries);
    }

private slots:
    void hyphenationAndReflow()
    {
        QTemporaryDir tmp;
        const auto file = [&](const QByteArray &mode) {
            const auto path = tmp.filePath(QString::fromLatin1(mode)+".epub");
            const QByteArray text =
                "The remarkable illustrations accompanied an exceptionally interesting description of "
                "the architectural transformation. The librarian enthusiastically recommended another "
                "beautifully illustrated collection of extraordinary photographs. ";
            publication(path,"<p lang='en' style='text-align:justify;hyphens:" + mode + "'>" + text.repeated(28) + "</p>");
            return path;
        };
        ReaderProcess automatic(file("auto")), manual(file("manual"));
        const std::atomic_bool stop = false;
        PageLayout layout{{502,697},19};
        const auto first = automatic.index(layout,{},stop);
        const auto plain = manual.index(layout,{},stop);
        QVERIFY(!first.pages.isEmpty());
        QVERIFY(first.pages.size() < plain.pages.size());
        const auto picture = automatic.paint(layout,1,{934,1296},stop);
        QVERIFY(!picture.isNull());
        const auto small = automatic.index({{310,421},19},{},stop);
        QVERIFY(small.pages.size() > first.pages.size());
        QCOMPARE(automatic.index(layout,{},stop).pages,first.pages);
        QCOMPARE(automatic.paint(layout,1,{934,1296},stop),picture);
        QCOMPARE(manual.index(layout,{},stop).pages,plain.pages);
    }

    void colorProfile()
    {
        QTemporaryDir tmp;
        const auto path = tmp.filePath("color.epub");
        QImage swatch(320,200,QImage::Format_RGB32);
        swatch.fill(QColor(90,180,140));
        swatch.setColorSpace(QColorSpace::AdobeRgb);
        QBuffer png;
        QVERIFY(png.open(QIODevice::WriteOnly));
        QVERIFY(swatch.save(&png,"PNG"));
        publication(path,"<img src='color.png' alt='Test'/>",png.data());
        ReaderProcess reader(path);
        const std::atomic_bool stop = false;
        const auto page = reader.paint({},1,{500,694},stop);
        QVERIFY(!page.isNull());
        const auto color = page.pixelColor(100,100);
        const auto expected = swatch.convertedToColorSpace(QColorSpace::SRgb).pixelColor(0,0);
        QCOMPARE(color.alpha(),255);
        QVERIFY(qAbs(color.red()-expected.red()) < 4);
        QVERIFY(qAbs(color.green()-expected.green()) < 4);
        QVERIFY(qAbs(color.blue()-expected.blue()) < 4);
        // Missing second leaf and empty text must leave the channel aligned.
        QVERIFY(reader.paint({},2,{500,694},stop).isNull());
        QCOMPARE(reader.index({},{},stop).pages.size(),1);
        QCOMPARE(reader.paint({},1,{500,694},stop),page);
    }

    void damagedBook()
    {
        QTemporaryDir tmp;
        const auto path = tmp.filePath("broken.epub");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Incomplete archive");
        file.close();
        const std::atomic_bool stop = false;
        ReaderProcess reader(path);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,reader.index({},{},stop));
        QVERIFY(!reader.running());
    }
};

QTEST_GUILESS_MAIN(EngineTest)
#include "engine.moc"
