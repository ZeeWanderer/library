#include "../epub_fixture.h"
#include "reader.h"

#include <QBuffer>
#include <QColorSpace>
#include <QImage>
#include <QTemporaryDir>
#include <atomic>

import library.catalog;
import library.epub;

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

    void declaredEncoding()
    {
        QTemporaryDir tmp;
        const auto clean = tmp.filePath("clean.epub");
        const auto conflict = tmp.filePath("conflict.epub");
        const QByteArray paragraph = "<p>She’s reading “Chapter Two” — the sailor’s tale.</p>";
        writeChapters(clean,{paragraph.repeated(34)});
        writeChapters(conflict,{paragraph.repeated(34)},0,{},{},
                      "<meta http-equiv='Content-Type' content='text/html; charset=windows-1252'/>");
        const std::atomic_bool stop = false;
        ReaderProcess reference(clean), reader(conflict);
        for (const auto &layout : {PageLayout{{500,694},19}, PageLayout{{405,570},22}}) {
            const auto pages = reader.index(layout,{},stop).pages;
            QVERIFY(pages.size() > 1);
            QVERIFY(pages.first().contains("She’s"));
            QCOMPARE(pages,reference.index(layout,{},stop).pages);
            const auto raster = reader.paint(layout,1,layout.size,stop);
            QVERIFY(!raster.isNull());
            QCOMPARE(raster,reference.paint(layout,1,layout.size,stop));
        }
    }

    void existingCursorAfterDecodingFix()
    {
        ReadingIndex book;
        book.pages = {"Opening", "Here’s the passage that moved", "Last page"};
        book.spinePages = {1};
        book.finish(false);
        QString cursor;
        const auto saved = QStringLiteral("text-v2:1:40:40:0:3:Hereâsthepassagethatmoved");
        QCOMPARE(book.pageAt(saved,&cursor),2);
        QCOMPARE(cursor,book.location(2));
        QCOMPARE(book.pageAt(cursor),2);
        // A repeated passage is insufficient evidence to override an offset.
        ReadingIndex repeated;
        repeated.pages = {book.pages[1],book.pages[1]};
        repeated.spinePages = {1};
        repeated.finish(false);
        QCOMPARE(repeated.pageAt(saved,&cursor),2);
        QCOMPARE(cursor,saved);
    }

    void resumePlate_data()
    {
        QTest::addColumn<QByteArray>("plate");
        QTest::addColumn<int>("expected");
        const QByteArray image = "<section><img src='plate.png'/></section>";
        QTest::newRow("one-page") << image << 2;
        QTest::newRow("padded-svg") << QByteArray(
            "<div><svg xmlns='http://www.w3.org/2000/svg' height='100%' width='100%' viewBox='0 0 120 180'"
            " xmlns:xlink='http://www.w3.org/1999/xlink'><image height='180' width='120' xlink:href='plate.png'/>"
            "</svg></div>") << 3;
        QTest::newRow("ambiguous") << (image + QByteArray("<p>...</p>").repeated(80)) << 1;
    }

    void resumePlate()
    {
        QFETCH(QByteArray,plate);
        QFETCH(int,expected);
        QTemporaryDir tmp;
        const auto path = tmp.filePath("picture.epub");
        QImage image(120,180,QImage::Format_RGB32);
        image.fill(Qt::blue);
        QBuffer bytes;
        QVERIFY(bytes.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&bytes,"PNG"));
        writeChapters(path,{"<p>Beginning</p>",plate,"<p>End</p>"},
                      0,bytes.data(),"epubcfi(/4/2/4/2/2@0.4:24)");
        const auto root = tmp.filePath("plate.library");
        const auto id = Catalog::create(root);
        Catalog catalog(root);
        const auto file = catalog.importFile({path,"Books"});
        ReaderDocument reader;
        reader.repaginate({500,694},{500,694},19);
        reader.open(catalog.filePath(file),file,root,id);
        QTRY_VERIFY_WITH_TIMEOUT(reader.available(),10000);
        if (expected != 2)
            QVERIFY(reader.count() > 3);
        QCOMPARE(reader.position(),expected);
        if (expected != 1)
            QVERIFY(reader.location().startsWith("text-v2:2:"));
        reader.repaginate({405,570},{405,570},22);
        QTRY_VERIFY_WITH_TIMEOUT(reader.available(),10000);
        QCOMPARE(reader.position(),expected);
    }

    void illustrationBeforeText()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("catalog"), path = tmp.filePath("plate.epub");
        QImage image(120,180,QImage::Format_RGB32);
        image.fill(Qt::blue);
        QBuffer bytes;
        QVERIFY(bytes.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&bytes,"PNG"));
        writeChapters(path,{"<p>Beginning</p>","<div><img style='width:380pt;height:625pt' src='plate.png'/></div>"
            "<p style='margin-top:80pt'>After the illustration</p>"},0,bytes.data());
        const auto id = Catalog::create(root);
        Catalog catalog(root);
        const auto file = catalog.importFile({path,"Books"});
        const auto open = [&](ReaderDocument &reader) {
            reader.repaginate({500,694},{500,694},19);
            reader.open(catalog.filePath(file),file,root,id);
            QTRY_VERIFY_WITH_TIMEOUT(reader.available(),10000);
            QCOMPARE(reader.count(),3);
            QVERIFY(reader.resumeWarning().isEmpty());
        };
        {
            ReaderDocument reader;
            open(reader);
            reader.jump(2);
            QTRY_COMPARE(reader.position(),2);
            QCOMPARE(reader.location(),"text-v2:2:0:9:1:2:Aftertheillustration");
            QTRY_VERIFY(!catalog.readingPosition(file).locator.isEmpty());
        }
        ReaderDocument reopened;
        open(reopened);
        QCOMPARE(reopened.position(),2);
        const auto output = tmp.filePath("export.epub");
        catalog.exportEpub(file,output);
        QCOMPARE(readEpub(output).locator,"epubcfi(/4/2/4@0:0)");
        const auto original = catalog.readingPosition(file);
        QVERIFY(!embedExportPosition(path,{original.fallback,original.timestamp}));
    }

    void resumeFromCalibre()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("fixture.library");
        const auto path = tmp.filePath("conflict.epub");
        const QByteArray filler = "<p>The sailor’s map led through the harbour, across the bay and beyond the islands.</p>";
        const QByteArray cfi = "epubcfi(/4/2/4/122/2:6)";
        writeChapters(path,{"<p>First page</p>",filler.repeated(60) +
                      "<p><i>At dusk</i> near Lantern Point the boats came back.</p>"},0,{},cfi,
                      "<meta http-equiv='Content-Type' content='text/html; charset=windows-1252'/>");
        const auto id = Catalog::create(root);
        Catalog catalog(root);
        const auto file = catalog.importFile({path,"Books"});
        const auto copy = catalog.filePath(file);
        const auto open = [&](ReaderDocument &reader, QSize size, int font) {
            reader.repaginate(size,size,font);
            reader.open(copy,file,root,id);
            QTRY_VERIFY_WITH_TIMEOUT(reader.available() || !reader.error().isEmpty(),10000);
            QVERIFY2(reader.error().isEmpty(),qPrintable(reader.error()));
        };
        for (const auto &layout : {PageLayout{{500,694},19}, PageLayout{{405,570},22}}) {
            ReaderDocument reader;
            open(reader,layout.size,layout.font);
            QVERIFY(reader.position() > 2);
            QVERIFY(reader.location().startsWith("text-v2:2:"));
            QVERIFY2(reader.location().endsWith("LanternPointtheboatscameback"),qPrintable(reader.location()));
            QCOMPARE(catalog.readingPosition(file).locator,QString::fromLatin1(cfi));
        }
        {
            ReaderDocument reader;
            open(reader,{500,694},19);
            reader.jump(1);
            QTRY_VERIFY(reader.ready(1,1));
            reader.settle(1);
            QTRY_VERIFY(catalog.readingPosition(file).locator.startsWith("epubcfi(/2/2/"));
            QVERIFY(catalog.readingPosition(file).fallback.startsWith("text-v2:1:"));
        }
        ReaderDocument reopened;
        open(reopened,{405,570},22);
        QCOMPARE(reopened.position(),1);
        QCOMPARE(readEpub(copy).locator,QString::fromLatin1(cfi));
    }

    void migrateAndExport()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("catalog"), path = tmp.filePath("story.epub");
        writeChapters(path,{"<p>First page</p>","<p>Follow the lantern across the harbour.</p>"});
        const auto id = Catalog::create(root);
        Catalog catalog(root);
        const auto file = catalog.importFile({path,"Books"});
        const auto timestamp = QStringLiteral("2026-01-01T00:00:00Z");
        const auto old = QStringLiteral("text-v2:2:6:15:0:2:thelanternacrosstheharbour");
        catalog.saveLocation(file,{old,timestamp});
        const auto before = catalog.readingPosition(file);
        ReaderDocument reader;
        reader.repaginate({500,694},{500,694},19);
        reader.open(catalog.filePath(file),file,root,id);
        QTRY_VERIFY_WITH_TIMEOUT(reader.available(),10000);
        QCOMPARE(reader.position(),2);
        QVERIFY(reader.resumeWarning().isEmpty());
        QTRY_COMPARE(catalog.readingPosition(file).locator,"epubcfi(/4/2/4/2/1:7)");
        const auto migrated = catalog.readingPosition(file);
        QCOMPARE(migrated.timestamp,timestamp);
        QCOMPARE(migrated.spinePath,"c2.xhtml");
        QCOMPARE(migrated.sectionHash.size(),32);
        QCOMPARE(migrated.fallback,old);
        const auto output = tmp.filePath("export.epub");
        catalog.exportEpub(file,output);
        QCOMPARE(readEpub(output).locator,migrated.locator);
        QCOMPARE(readEpub(output).timestamp,timestamp);
        QVERIFY(readEpub(catalog.filePath(file)).locator.isEmpty());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.exportEpub(file,output));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.exportEpub(file,root+"/test.epub"));
        // A stale conversion and an older state writer must lose to an intentional turn.
        reader.jump(1);
        QTRY_COMPARE(reader.position(),1);
        QTRY_VERIFY(catalog.readingPosition(file).locator.startsWith("epubcfi(/2/"));
        catalog.upgradeLocation(file,before,migrated);
        catalog.saveLocation(file,before);
        QVERIFY(catalog.readingPosition(file).locator.startsWith("epubcfi(/2/"));
    }

    void unresolvedResume()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("catalog"), path = tmp.filePath("story.epub");
        writeChapters(path,{"<p>First page</p>","<p>Previous position</p>"},0,{},"epubcfi(/4/2/4/2/1:0)");
        const auto id = Catalog::create(root);
        Catalog catalog(root);
        const auto file = catalog.importFile({path,"Books"});
        const auto bad = QStringLiteral("epubcfi(/8/2/4/2/1:20)");
        catalog.saveLocation(file,{bad,"2025-01-01T00:00:00Z"});
        ReaderDocument reader;
        reader.repaginate({500,694},{500,694},19);
        reader.open(catalog.filePath(file),file,root,id);
        QTRY_VERIFY_WITH_TIMEOUT(reader.available(),10000);
        QCOMPARE(reader.position(),2);
        QVERIFY(!reader.resumeWarning().isEmpty());
        reader.jump(1);
        reader.settle(1);
        QCOMPARE(reader.position(),2);
        QCOMPARE(catalog.readingPosition(file).locator,bad);
        reader.continueReading();
        reader.jump(1);
        QTRY_COMPARE(reader.position(),1);
        QTRY_VERIFY(catalog.readingPosition(file).locator.startsWith("epubcfi(/2/"));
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
