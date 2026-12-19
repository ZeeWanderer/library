#include "../epub_fixture.h"

#include <QCryptographicHash>
#include <QBuffer>
#include <QImage>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QTest>
#include <cstdlib>

import library.catalog;
import library.coverimage;
import library.epub;

static Import releaseImport(const QString &source)
{
    return {source, "Fantasy", {}, "next", 3};
}

void execute(const QString &root, const QString &sql, int expectedCount = -1)
{
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", "test");
        db.setDatabaseName(root + "/catalog.sqlite");
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(sql));
        if (expectedCount >= 0) {
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), expectedCount);
        }
        q.finish();
        db.close();
    }
    QSqlDatabase::removeDatabase("test");
}

class CatalogTest final : public QObject {
    Q_OBJECT
private slots:
    void artworkSlots()
    {
        QTemporaryDir temp;
        const auto novel = temp.filePath("novel.epub");
        writeNovel(novel,true);
        const auto original = readEpub(novel,false,true);
        const auto missing = planEpubCover(novel,"jpg");
        QVERIFY(missing.add);
        QVERIFY(missing.updatedPackage.contains("cover-image"));
        writeEpubCover(novel,missing,"new jacket");
        QCOMPARE(readEpub(novel,true).cover,"new jacket");
        const auto updated = readEpub(novel,false,true);
        QCOMPARE(updated.spine,original.spine);
        QCOMPARE(updated.locator,original.locator);
        QCOMPARE(updated.timestamp,original.timestamp);
        const auto again = planEpubCover(novel,"jpg");
        QVERIFY(!again.add);
        QVERIFY(again.updatedPackage.isEmpty());
        writeEpubCover(novel,again,"next jacket");
        QCOMPARE(epubInventory(novel)["images"],1);

        const auto book = temp.filePath("book.epub");
        QList<QPair<QByteArray,QByteArray>> files{
            {"mimetype","application/epub+zip"},
            {"META-INF/container.xml","<container><rootfile full-path='OPS/book.opf'/></container>"},
            {"OPS/book.opf","<package version='2.0' xmlns='http://www.idpf.org/2007/opf'>"
             "<metadata><meta name='cover' content='images/cover.jpg'/></metadata><manifest>"
             "<item id='cover.jpg' href='images/cover.jpg' media-type='image/jpeg'/>"
             "<item id='page' href='a.xhtml' media-type='application/xhtml+xml'/></manifest>"
             "<spine><itemref idref='page'/></spine></package>"},
            {"OPS/a.xhtml","<html><body><img src='images/cover.jpg'/></body></html>"},
            {"OPS/images/cover.jpg","original"}};
        writeEpub(book,files);
        QCOMPARE(readEpub(book,true).cover,"original");
        const auto repair = planEpubCover(book,"jpg");
        QVERIFY(!repair.add);
        QVERIFY(repair.updatedPackage.contains("content=\"cover.jpg\""));
        writeEpubCover(book,repair,"edited");
        QCOMPARE(readEpub(book,true).cover,"edited");
        QCOMPARE(readEpub(book,false,true).spine,QStringList{"OPS/a.xhtml"});
        auto conflicting = files;
        conflicting[2].second.replace("</manifest>","<item id='other' href='other.png' media-type='image/png' "
                                      "properties='cover-image'/></manifest>");
        conflicting.append(qMakePair(QByteArray("OPS/other.png"),QByteArray("other")));
        const auto ambiguous = temp.filePath("conflicting.epub");
        writeEpub(ambiguous,conflicting);
        QCOMPARE(planEpubCover(ambiguous,"jpg").reason,"Ambiguous cover declaration");

        auto repeatedImage = files;
        repeatedImage[3].second.replace("</body>","<img src='./images/cover.jpg'/></body>");
        const auto reused = temp.filePath("reused.epub");
        writeEpub(reused,repeatedImage);
        QVERIFY(!planEpubCover(reused,"jpg").reason.isEmpty());

        auto shared = files;
        shared[2].second.replace("</manifest>","<item id='second' href='b.xhtml' media-type='application/xhtml+xml'/></manifest>");
        shared[2].second.replace("</spine>","<itemref idref='second'/></spine>");
        shared.append(qMakePair(QByteArray("OPS/b.xhtml"),QByteArray("<svg><image href='./images/cover.jpg'/></svg>")));
        const auto repeated = temp.filePath("shared.epub");
        writeEpub(repeated,shared);
        QVERIFY(!planEpubCover(repeated,"jpg").reason.isEmpty());
        files.append(qMakePair(QByteArray("META-INF/signatures.xml"),QByteArray("signed")));
        const auto protectedBook = temp.filePath("signed.epub");
        writeEpub(protectedBook,files);
        QVERIFY(!planEpubCover(protectedBook,"jpg").reason.isEmpty());
    }

    void interruptedCover()
    {
        // Block SQLite COMMIT after publication, then kill the editor. On
        // reopening, the missing receipt must restore the exact input bytes.
        QTemporaryDir tmp;
        const auto root = tmp.filePath("library");
        Catalog::create(root);
        const auto source = tmp.filePath("book.epub");
        writeNovel(source,true);
        const auto file = Catalog(root).importFile({source,"Books"});
        const auto path = Catalog(root).filePath(file);
        const auto marker = root + "/.publish-pending.json";
        auto content = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const auto original = content(path);
        QVERIFY(!original.isEmpty());
        {
            auto reader = QSqlDatabase::addDatabase("QSQLITE","cover-snapshot");
            reader.setDatabaseName(root + "/catalog.sqlite");
            QVERIFY(reader.open());
            QVERIFY(reader.transaction());
            QSqlQuery snapshot(reader);
            QVERIFY(snapshot.exec("SELECT id FROM library") && snapshot.next());
            snapshot.finish();
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(),{"--cover",root});
            QVERIFY(child.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(marker) && content(path) != original,2000);
            child.kill();
            QVERIFY(child.waitForFinished());
            QVERIFY(reader.rollback());
        }
        QSqlDatabase::removeDatabase("cover-snapshot");
        Catalog reopened(root);
        QCOMPARE(content(reopened.filePath(file)),original);
        QVERIFY(!QFileInfo::exists(marker));
        QVERIFY(!reopened.books().first().customCover);
        QCOMPARE(reopened.books().first().revision,1);
        QVERIFY(QDir(root).entryList({".cover-*"},QDir::Files|QDir::Hidden).isEmpty());
    }

    void textLocation()
    {
        QTemporaryDir temp;
        const auto path = temp.filePath("points.epub");
        writeNovel(path);
        const auto book = readEpub(path,false,true);
        const auto native = epubAnchor(path,book,"epubcfi(/6/2/4/4/1:21)");
        const auto standard = epubAnchor(path,book,"epubcfi(/6/6[c3]!/4/4/1:21)");
        QVERIFY(native.before.startsWith("Chapter3Bynoon"));
        QCOMPARE(native.before,standard.before);
        QCOMPARE(native.after,standard.after);
        QVERIFY(epubAnchor(path,book,"epubcfi(/6/2/4/4/1:5000)").before.isEmpty());
        QVERIFY(epubAnchor(path,book,"epubcfi(/24/2/4/4/1:2)").before.isEmpty());
        QVERIFY(epubAnchor(path,book,"epubcfi(/3/2/4/4/1:2)").before.isEmpty());
    }

    void calibreOffsets()
    {
        QTemporaryDir tmp;
        const auto path = tmp.filePath("inline.epub");
        writeChapters(path,{"<p>ab😀<em>nested</em>cd<strong>skipped</strong>efgh</p>"
                            "<p id='here'><i>word</i>later</p>"
                            "<h1><span id='marker'/><span/>Heading</h1>"});
        const auto book = readEpub(path,false,true);
        const auto at = [&](const QString &steps) { return epubAnchor(path,book,"epubcfi(/2/2/4/" + steps + ")"); };
        const auto sibling = at("2/1:7");
        QCOMPARE(sibling.before,"abnestedcdskippede");
        QVERIFY(sibling.after.startsWith("fghwordlater"));
        QCOMPARE(at("4[here]/2:2").after,"terHeading");
        QCOMPARE(at("6/2[marker]:0").after,"Heading");
        QCOMPARE(at("4[wrong]/2:2").section,0);
        QCOMPARE(at("4/2:6").section,0);
        QCOMPARE(epubAnchor(path,book,"epubcfi(/6/2[c1]!/4/2/1:7)").section,0);
        QCOMPARE(epubAnchor(path,book,"epubcfi(/6/2[c1]!/4/2/3:1)").after,"dskippedefghwordlaterHeading");
    }

    void calibreSpine()
    {
        QTemporaryDir tmp;
        const auto path = tmp.filePath("order.epub");
        writeChapters(path,{"<p>First</p>","<p id='cont'>Contents</p>","<p>Copyright</p>"},2,
                      {},"epubcfi(/6/2/4/2[cont]/1:0)");
        const auto book = readEpub(path,false,true);
        const auto point = epubAnchor(path,book,book.locator);
        QCOMPARE(point.section,2);
        QCOMPARE(point.after,"Contents");
        QCOMPARE(epubAnchor(path,book,"epubcfi(/4/2/4/2[cont]/1:0)").section,2);
        QCOMPARE(epubAnchor(path,book,"epubcfi(/4/2/4/2/1:0)").after,"Copyright");
        QCOMPARE(epubAnchor(path,book,"epubcfi(/6/4[c2]!/4/2/1:0)").after,"Contents");
        QVERIFY(updateEpubPosition(path,point,"2026-01-01T01:02:03Z"));
        QCOMPARE(readEpub(path).locator,"epubcfi(/6/2/4/2/1:0)");
        const auto duplicate = tmp.filePath("duplicate.epub");
        writeChapters(duplicate,{"<p id='cont'>First</p>","<p id='cont'>Other</p>"},1);
        QCOMPARE(epubAnchor(duplicate,readEpub(duplicate,false,true),"epubcfi(/4/2/4/2[cont]/1:0)").section,0);
    }

    void calibreImages()
    {
        QTemporaryDir tmp;
        const auto path = tmp.filePath("plates.epub");
        writeChapters(path,{"<section><img src='plate.png'/></section>","<img/><img/>","<p>Text<img/></p>"});
        const auto book = readEpub(path,false,true);
        const auto point = epubAnchor(path,book,"epubcfi(/2/2/4/2/2@0.4:24)");
        QVERIFY(point.singleImage);
        QCOMPARE(point.vertical,24);
        QVERIFY(epubAnchor(path,book,"epubcfi(/2/2/4/2@49.94:50)").singleImage);
        for (const auto &bad : {"epubcfi(/2/2/4/4@1:24)", "epubcfi(/2/2/4/2/2@101:24)",
                                "epubcfi(/2/2/4/2/2@0:101)", "epubcfi(/4/2/4/2@0:2)",
                                "epubcfi(/6/2/4/2/2@1:1)"})
            QCOMPARE(epubAnchor(path,book,bad).section,0);
    }

    void viewerAtImport()
    {
        QTemporaryDir tmp;
        const auto previous = qgetenv("XDG_CONFIG_HOME");
        const auto restore = qScopeGuard([&] {
            if (previous.isNull()) qunsetenv("XDG_CONFIG_HOME");
            else qputenv("XDG_CONFIG_HOME",previous);
        });
        qputenv("XDG_CONFIG_HOME",tmp.path().toUtf8());
        const auto source = tmp.filePath("original.epub");
        writeNovel(source,true);
        const auto directory = tmp.filePath("calibre/viewer/annots");
        QVERIFY(QDir().mkpath(directory));
        const auto key = QCryptographicHash::hash(source.toUtf8(),QCryptographicHash::Sha256).toHex();
        QFile profile(directory+"/"+key+".json");
        QVERIFY(profile.open(QIODevice::WriteOnly));
        profile.write(R"json([{"type":"last-read","pos_type":"epubcfi","pos":"epubcfi(/8/2/4/2/1:0)","timestamp":"2025-06-01T00:00:00Z"}])json");
        profile.close();
        const auto root = tmp.filePath("managed");
        Catalog::create(root);
        Catalog catalog(root);
        const auto file = catalog.importFile({source,"Books"});
        QVERIFY(profile.remove());
        QCOMPARE(catalog.readingPositions(file).size(),2);
        QCOMPARE(catalog.readingPosition(file).source,"viewer");
        const auto exported = tmp.filePath("copy.epub");
        catalog.exportEpub(file,exported);
        QCOMPARE(readEpub(exported).locator,"epubcfi(/8/2/4/2/1:0)");
        QCOMPARE(readEpub(source).locator,readEpub(catalog.filePath(file)).locator);
    }

    void positionIdentity()
    {
        QTemporaryDir tmp;
        const auto path = tmp.filePath("original.epub");
        writeChapters(path,{"<p>Original chapter</p>","<p>Other chapter</p>"});
        const auto book = readEpub(path,false,true);
        const auto point = epubAnchor(path,book,"epubcfi(/2/2/4/2/1:1)");
        const auto saved = portablePosition(path,point,"text-v2:1:1:1:0:1:riginalchapter","2026-01-01T00:00:00Z");
        bool compatible = false;
        QCOMPARE(savedAnchor(path,book,saved,compatible).offset,1);
        QVERIFY(compatible);
        const auto replacement = tmp.filePath("replacement.epub");
        writeChapters(replacement,{"<p>Unrelated document</p>","<p>Other chapter</p>"});
        QCOMPARE(savedAnchor(replacement,readEpub(replacement,false,true),saved,compatible).section,0);
        QVERIFY(!compatible);
        QVERIFY(!embedExportPosition(replacement,saved));
        QVERIFY(readEpub(replacement).locator.isEmpty());
    }

    void relocateWithOriginalQuote()
    {
        QTemporaryDir tmp;
        const auto original = tmp.filePath("story.epub");
        const QByteArray body = "<p>Beyond the harbour at dawn, the little boat sails out to sea.</p>";
        writeChapters(original,{body});
        const auto point = epubAnchor(original,readEpub(original,false,true),"epubcfi(/2/2/4/2/1:28)");
        const auto saved = portablePosition(original,point,"cache","2026-01-01T00:00:00Z");
        QCOMPARE(saved.quoteBefore,"Beyond the harbour at dawn, ");
        QCOMPARE(saved.quoteAfter,"the little boat sails out to sea.");
        const auto revised = tmp.filePath("revised.epub");
        writeChapters(revised,{"<p>New preface</p>"+body});
        bool compatible = true;
        const auto recovered = savedAnchor(revised,readEpub(revised,false,true),saved,compatible);
        QVERIFY(!compatible);
        QCOMPARE(recovered.after,point.after);
        QVERIFY(embedExportPosition(revised,saved));
        QCOMPARE(readEpub(revised).locator,"epubcfi(/2/2/4/4/1:28)");
        const auto repeated = tmp.filePath("repeated.epub");
        writeChapters(repeated,{body+body});
        QCOMPARE(savedAnchor(repeated,readEpub(repeated,false,true),saved,compatible).section,0);
        QVERIFY(!embedExportPosition(repeated,saved));
    }

    void calibreRoundTrip()
    {
        QTemporaryDir temp;
        const auto path = temp.filePath("portable.epub");
        writeNovel(path,true);
        auto book = readEpub(path,false,true);
        const auto stamp = QStringLiteral("2026-03-17T16:04:02.123Z");
        const auto passage = epubAnchor(path,book,"epubcfi(/4/2/4/6/1:25)");
        QVERIFY(updateEpubPosition(path,passage,stamp));
        book = readEpub(path,false,true);
        QCOMPARE(book.locator,"epubcfi(/4/2/4/6/1:25)");
        QCOMPARE(book.timestamp,stamp);
        const auto reloaded = epubAnchor(path,book,book.locator);
        QCOMPARE(reloaded.after,passage.after);
        QCOMPARE(reloaded.before,passage.before);
        QVERIFY(!updateEpubPosition(path,{"","not a real passage",2,7},stamp));
        const auto plain = temp.filePath("unmarked.epub");
        writeNovel(plain);
        QVERIFY(!updateEpubPosition(plain,passage,stamp));
        QVERIFY(readEpub(plain).locator.isEmpty());
    }

    void calibreAnnotationsSurvive()
    {
        QTemporaryDir temp;
        const auto path = temp.filePath("marks.epub");
        const auto original = QJsonDocument::fromJson(R"json([
            {"type":"bookmark","title":"Here","pos":"epubcfi(/2/2/4/4/1:10)"},
            {"type":"last-read","timestamp":"2022-01-01T00:00:00Z","pos_type":"epubcfi","pos":"epubcfi(/2/2/4/4/1:8)","extra":45},
            {"type":"highlight","notes":"Do not drop this","style":{"color":"blue"}},
            {"type":"last-read","timestamp":"2023-01-01T00:00:00Z","pos_type":"epubcfi","pos":"epubcfi(/4/2/4/4/1:10)","removed":true}
        ])json");
        writeNovel(path,false,3,0,"encoding=json+base64:\n"+original.toJson().toBase64());
        const auto stamp = QStringLiteral("2026-03-17T16:04:02.123Z");
        const auto dest = QStringLiteral("epubcfi(/6/2/4/4/1:0)");
        const auto point = epubAnchor(path,readEpub(path,false,true),dest);
        QVERIFY(updateEpubPosition(path,point,stamp));
        auto *zip = zip_open(QFile::encodeName(path),ZIP_RDONLY|ZIP_CHECKCONS,nullptr);
        QVERIFY(zip);
        auto *file = zip_fopen(zip,"META-INF/calibre_bookmarks.txt",0);
        QVERIFY(file);
        QByteArray raw(4096,Qt::Uninitialized);
        const auto length = zip_fread(file,raw.data(),raw.size());
        zip_fclose(file);
        zip_discard(zip);
        QVERIFY(length > 0 && length < raw.size());
        raw.truncate(length);
        QVERIFY(raw.startsWith("encoding=json+base64:\n"));
        const auto saved = QJsonDocument::fromJson(QByteArray::fromBase64(raw.mid(raw.indexOf('\n')+1)));
        auto expected = original.array();
        auto active = expected.at(1).toObject();
        active["pos"] = dest;
        active["timestamp"] = stamp;
        expected[1] = active;
        QCOMPARE(saved.array(),expected);

        const auto old = temp.filePath("legacy.epub");
        const QByteArray legacy = "calibre_current_page_bookmark*|!|?|*1*|!|?|*/2/4/4/1:21\n";
        writeNovel(old,false,3,0,legacy);
        QCOMPARE(readEpub(old,false,true).locator,"epubcfi(/4/2/4/4/1:21)");
        QVERIFY(updateEpubPosition(old,point,stamp));
        QCOMPARE(readEpub(old).locator,dest);
        const auto mixed = temp.filePath("mixed.epub");
        writeNovel(mixed,false,3,0,legacy+"my bookmark*|!|?|*2*|!|?|*/2/4/2/1:1");
        QVERIFY(!updateEpubPosition(mixed,point,stamp));

        // A lenient second decode would turn damaged annotation data into
        // an empty array and discard all the other marks on export.
        const auto malformed = temp.filePath("malformed.epub");
        writeNovel(malformed,false,3,0,"encoding=json+base64:\n!"+original.toJson().toBase64());
        QVERIFY(!embedExportPosition(malformed,{dest,stamp}));
    }

    void guidanceUpgrade()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("managed");
        Catalog::create(root);
        Catalog catalog(root, Catalog::Access::ReadOnly);
        const auto read = [&](const QString &name) {
            QFile file(root + "/" + name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto write = [&](const QString &name, const QByteArray &bytes) {
            QFile file(root + "/" + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
        };
        const auto encode = [](const QJsonObject &obj) {
            return QJsonDocument(obj).toJson(QJsonDocument::Compact);
        };
        const QString shard = ".context/records/librarian.jsonl";
        const QString manifest = ".context/library-defaults.json";
        const auto stock = read(shard);
        auto hashes = QJsonDocument::fromJson(read(manifest)).object();
        QVERIFY(hashes.size() >= 3);
        const auto guide = read("AGENTS.md");
        QVERIFY(guide.contains("agent-workflow"));
        write("AGENTS.md", guide + "Local addition");
        write("AGENTS.local.md", "Local preferences");
        QByteArray mixed, expected;
        for (const auto &line : stock.trimmed().split('\n')) {
            auto record = QJsonDocument::fromJson(line).object();
            const auto key = record["id"].toString();
            if (key == "librarian:releases") continue; // deliberately removed
            if (key == "librarian:quality") {
                record["answer"] = "An older default";
                hashes[key] = QString::fromLatin1(QCryptographicHash::hash(
                    encode(record), QCryptographicHash::Sha256).toHex());
            }
            if (key == "librarian:placement") record["answer"] = "Custom placement";
            mixed += encode(record) + '\n';
            expected += (key == "librarian:placement" ? encode(record) : line) + '\n';
        }
        const auto extra = QByteArray("{\"id\":\"librarian:zlocal\",\"answer\":\"Keep this\"}\n");
        write(shard, mixed + extra);
        write(manifest, encode(hashes));
        catalog.refreshInstructions();
        catalog.refreshInstructions();
        QCOMPARE(read(shard), expected + extra);
        QVERIFY(read(shard).contains("Custom placement"));
        QCOMPARE(read("AGENTS.md"), guide + "Local addition");
        QCOMPARE(read("AGENTS.local.md"), "Local preferences");
        write("AGENTS.md", "Owner instructions");
        write(".context/records/format.json", "{\"dotcontext\":99}");
        write(shard, "foreign");
        catalog.refreshInstructions();
        QCOMPARE(read("AGENTS.md"), "Owner instructions");
        QCOMPARE(read(shard), "foreign");
    }

    void interruptedPublication_data()
    {
        QTest::addColumn<bool>("published");
        QTest::addColumn<bool>("committed");
        QTest::newRow("before-rename") << false << false;
        QTest::newRow("before-commit") << true << false;
        QTest::newRow("after-commit") << true << true;
    }

    void interruptedPublication()
    {
        QFETCH(bool, published);
        QFETCH(bool, committed);
        QTemporaryDir temp;
        const auto root = temp.filePath("import.library");
        const auto source = temp.filePath("book.epub");
        const auto marker = root + "/.publish-pending.json";
        const auto library = Catalog::create(root);
        writeBook(source);
        execute(root, "INSERT INTO pending_release VALUES ('next','Сонце',3)");
        QFile unrelated(root + "/.import-other");
        QVERIFY(unrelated.open(QFile::WriteOnly));
        QCOMPARE(unrelated.write("busy"), 4);
        unrelated.close();
        QByteArray record;
        QString fileId, target;
        {
            // An open read transaction permits BEGIN IMMEDIATE and the
            // rename, but holds the writer at COMMIT in rollback journal mode.
            auto reader = QSqlDatabase::addDatabase("QSQLITE", "snapshot");
            reader.setDatabaseName(root + "/catalog.sqlite");
            QVERIFY(reader.open());
            QVERIFY(reader.transaction());
            QSqlQuery snapshot(reader);
            QVERIFY(snapshot.exec("SELECT id FROM library") && snapshot.next());
            snapshot.finish();
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(), {"--publish", root, source});
            QVERIFY(child.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(marker), 2000);
            QFile pending(marker);
            QVERIFY(pending.open(QFile::ReadOnly));
            record = pending.readAll();
            pending.close();
            fileId = QJsonDocument::fromJson(record).object()["file"].toString();
            QVERIFY(!fileId.isEmpty());
            target = root + "/books/" + fileId.left(2) + "/" + fileId + ".epub";
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(target), 1000);
            if (committed) {
                QVERIFY(reader.rollback());
                QVERIFY(child.waitForFinished(5000));
                QCOMPARE(child.exitCode(), 0);
                // Restore the exact record as if the process died between
                // SQLite's commit and unlinking the record.
                QVERIFY(pending.open(QFile::WriteOnly));
                QCOMPARE(pending.write(record), record.size());
                pending.close();
            } else {
                child.kill();
                QVERIFY(child.waitForFinished(3000));
                QCOMPARE(child.exitStatus(), QProcess::CrashExit);
                QVERIFY(reader.rollback());
            }
        }
        QSqlDatabase::removeDatabase("snapshot");
        auto data = QJsonDocument::fromJson(record).object();
        if (!published) {
            // Reconstruct the pre-rename state without changing the inode.
            const auto stage = root + "/" + data["stage"].toString();
            QVERIFY(QFile::rename(target, stage));
            target = stage;
        }
        const auto request = releaseImport(source);
        {
            Catalog readOnly(root, Catalog::Access::ReadOnly);
            QCOMPARE(readOnly.generation(), int(committed));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, readOnly.importFile(request));
        }
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, (Catalog{root, Catalog::Access::Desktop, "another"}));
        if (!committed) {
            QFile pending(marker);
            data["library"] = "another";
            QVERIFY(pending.open(QFile::WriteOnly));
            QVERIFY(pending.write(QJsonDocument(data).toJson()) > 0);
            pending.close();
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, Catalog{root});
            QVERIFY(QFileInfo::exists(marker));
            QVERIFY(pending.open(QFile::WriteOnly));
            QCOMPARE(pending.write(record), record.size());
            pending.close();
        }
        QFile copy(target);
        QVERIFY(copy.open(QFile::ReadWrite));
        const auto original = copy.readAll();
        QVERIFY(!original.isEmpty());
        if (committed) {
            // A reader might have updated the published EPUB already.
            QCOMPARE(copy.write("changed"), 7);
            copy.close();
        } else {
            // Same inode and length, different bytes. Recovery must stop.
            QVERIFY(copy.seek(0));
            QCOMPARE(copy.write("!"), 1);
            QVERIFY(copy.flush());
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, Catalog{root});
            QVERIFY(QFileInfo::exists(target));
            QVERIFY(copy.seek(0));
            QCOMPARE(copy.write(original.left(1)), 1);
            copy.close();
            // A byte-identical replacement still belongs to someone else.
            QVERIFY(QFile::rename(target, target + ".original"));
            QVERIFY(QFile::copy(source, target));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, Catalog{root});
            QVERIFY(QFile::remove(target));
            QVERIFY(QFile::rename(target + ".original", target));
        }
        QVERIFY(QFileInfo::exists(marker));
        Catalog reopened(root);
        QCOMPARE(reopened.id(), library);
        QCOMPARE(reopened.generation(), int(committed));
        QCOMPARE(QFileInfo::exists(target), committed);
        QVERIFY(!QFileInfo::exists(marker));
        QVERIFY(QFileInfo::exists(unrelated.fileName()));
        execute(root, "SELECT count(*) FROM pending_release", !committed);
        for (const QString table : {"book_file", "acquisition", "progress", "import_receipt"})
            execute(root, "SELECT count(*) FROM " + table, committed);
        const auto imported = reopened.importFile(request);
        if (committed) {
            QCOMPARE(imported, fileId);
            QVERIFY(copy.open(QFile::ReadOnly));
            QCOMPARE(copy.readAll(), original + "changed");
        }
        QCOMPARE(reopened.importFile(request), imported);
        QCOMPARE(reopened.generation(), 1);
        QCOMPARE(reopened.books().size(), 1);
        QCOMPARE(reopened.books().first().locator, "epubcfi(/6/4)");
        execute(root, "SELECT count(*) FROM pending_release", 0);
        for (const QString table : {"book_file", "acquisition", "progress", "import_receipt"})
            execute(root, "SELECT count(*) FROM " + table, 1);
        QVERIFY(!QFileInfo::exists(marker));
    }

    void catalogUpgrade_data()
    {
        QTest::addColumn<int>("version");
        QTest::newRow("v1") << 1;
        QTest::newRow("v2") << 2;
    }

    void catalogUpgrade()
    {
        QFETCH(int,version);
        // Construct both published formats using their actual migrations.
        QTemporaryDir temp;
        const auto root = temp.path();
        QFile schema(":/catalog.sql");
        QVERIFY(schema.open(QFile::ReadOnly));
        for (const auto &statement : QString::fromUtf8(schema.readAll()).split(';'))
            if (!statement.trimmed().isEmpty())
                execute(root, statement);

        const QString id = "083c8f37-67c0-41ae-b278-f1007b4b2f0c";
        const QString file = "cb289ad1-a9ad-4082-ad80-97f13ea0b026";
        const QString path = "books/cb/" + file + ".epub";
        QVERIFY(QDir(root).mkpath("books/cb"));
        writeBook(temp.filePath(path));
        QFile book(temp.filePath(path));
        QVERIFY(book.open(QFile::ReadOnly));
        const auto bytes = book.readAll();
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        execute(root, "INSERT INTO library VALUES (1,'" + id + "')");
        execute(root, "INSERT INTO section VALUES ('s','Stories','stories')");
        execute(root, "INSERT INTO work VALUES ('w','s','Story','Author',7)");
        execute(root, "INSERT INTO edition VALUES ('e','w')");
        execute(root, "INSERT INTO book_file VALUES ('" + file + "','e','" + path
                      + "','story.epub',X'" + QString::fromLatin1(digest) + "'," + QString::number(bytes.size()) + ")");
        execute(root, "INSERT INTO progress VALUES ('" + file + "','embedded','epubcfi(/6/4)','2026-10-01T00:00:00Z')");
        execute(root, "INSERT INTO import_receipt SELECT sha256,sha256,sha256,id FROM book_file");
        if (version == 2) {
            QFile v2(":/catalog-v2.sql");
            QVERIFY(v2.open(QFile::ReadOnly));
            for (const auto &statement : QString::fromUtf8(v2.readAll()).split(';'))
                if (!statement.trimmed().isEmpty())
                    execute(root,statement);
        }

        for (const auto access : {Catalog::Access::ReadOnly, Catalog::Access::Curation})
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, (Catalog{root, access}));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, (Catalog{root, Catalog::Access::Desktop, "different"}));
        execute(root, "PRAGMA user_version", version);

        // An orphan survives all ALTERs and the version bump. Both must roll back.
        execute(root, "INSERT INTO edition VALUES ('bad','missing')");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Catalog{root});
        execute(root, "PRAGMA user_version", version);
        execute(root, "SELECT count(*) FROM pragma_table_info('library') WHERE name='generation'", version-1);
        execute(root, "SELECT count(*) FROM sqlite_master WHERE name='file_origin'", version-1);
        execute(root, "SELECT count(*) FROM pragma_table_info('progress') WHERE name='fallback'", 0);
        execute(root, "DELETE FROM edition WHERE id='bad'");

        for (const auto access : {Catalog::Access::Desktop, Catalog::Access::ReadOnly, Catalog::Access::Curation}) {
            Catalog catalog(root, access, id);
            QCOMPARE(catalog.id(), id);
            const auto books = catalog.books();
            QCOMPARE(books.size(), 1);
            QCOMPARE(books.first().fileId, file);
            QCOMPARE(books.first().revision, 7);
            QCOMPARE(books.first().locator, "epubcfi(/6/4)");
            const auto saved = catalog.readingPosition(file);
            QCOMPARE(saved.locator,books.first().locator);
            QCOMPARE(saved.source,"embedded");
            QCOMPARE(saved.timestamp,"2026-10-01T00:00:00Z");
            QVERIFY(saved.fallback.isEmpty() && saved.sectionHash.isEmpty());
            QCOMPARE(catalog.filePath(file), book.fileName());
            QCOMPARE(catalog.generation(), 0);
        }
        book.close();
        QVERIFY(book.open(QFile::ReadOnly));
        QCOMPARE(book.readAll(), bytes);
        execute(root, "PRAGMA user_version", 3);
        execute(root, "SELECT count(*) FROM import_receipt WHERE file_id='" + file + "'", 1);
        execute(root, "SELECT count(*) FROM sqlite_master WHERE name IN ('cover_choice','bibliography','reader_mark')", 0);

        Catalog stale(root);
        execute(root, "PRAGMA user_version=999");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, stale.saveLocation(file, {"epubcfi(/8/2)","2026-01-01T01:00:00Z"}));
        execute(root, "SELECT count(*) FROM progress", 1);
        execute(root, "PRAGMA user_version", 999);
    }

    void replacedRoot()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("first.library");
        const auto moved = temp.filePath("moved.library");
        const auto source = temp.filePath("book.epub");
        writeBook(source);
        Catalog::create(root);
        Catalog stale(root);
        QVERIFY(QDir().rename(root, moved));
        Catalog::create(root);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, stale.importFile({source, "Fantasy"}));
        QCOMPARE(Catalog(root).generation(), 0);
        QCOMPARE(Catalog(moved).generation(), 0);
    }

    void atomicMove()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("moves.library");
        Catalog::create(root);
        Catalog catalog(root);
        for (const QString name : {"One","Two","Three"}) {
            auto file = temp.filePath(name + ".epub");
            writeBook(file);
            catalog.importFile({file, name == "Three" ? "B" : "A"});
        }
        const auto generation = catalog.generation();
        const auto first = catalog.books()[0].workId;
        const auto second = catalog.books()[1].workId;
        const auto target = catalog.collections().last().id;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.moveWorks({first,"absent"},target,generation));
        QCOMPARE(catalog.generation(),generation);
        QCOMPARE(catalog.books().first().section,"A");
        catalog.moveWorks({first,second},target,generation);
        QCOMPARE(catalog.generation(),generation+1);
        QCOMPARE(catalog.books()[0].workId,first);
        QCOMPARE(catalog.books()[1].workId,second);
        for (const auto &work : catalog.books())
            QCOMPARE(work.section,"B");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.moveWorks({first},target,generation));
        catalog.moveWorks({first},target,generation+1);
        QCOMPARE(catalog.generation(),generation+1);
    }

    void booksIsACollection()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("shelves.library");
        Catalog::create(root);
        Catalog catalog(root);
        const auto home = catalog.collections().first();
        QCOMPARE(home.name, "Books");
        const auto add = [&](QString title, QString section) {
            QFile file(temp.filePath(title + ".pdf"));
            if (!file.open(QFile::WriteOnly) || file.write("%PDF-1.7") < 0)
                qFatal("Cannot create shelf fixture");
            file.close();
            return catalog.importFile({file.fileName(), section});
        };
        const auto titles = [&](QString section) {
            QStringList result;
            for (const auto &book : Catalog(root).books())
                if (book.section == section)
                    result.append(book.title);
            return result;
        };
        add("A","Fiction");
        add("B","Fiction");
        const auto fiction = catalog.collections().last();
        const auto b = catalog.books().first();
        QCOMPARE(titles("Books"), QStringList{});
        QCOMPARE(titles("Fiction"), QStringList({"B","A"}));
        // The default shelf starts empty in pre-existing catalogs. Reads
        // should not write a section, even when it is offered as a target.
        execute(root, "SELECT count(*) FROM section", 1);
        catalog.moveWorks({b.workId}, home.id, catalog.generation());
        QCOMPARE(catalog.collections().first().id, home.id);
        add("C","books");
        const auto file = add("Z","Books");
        const auto z = catalog.books().first();
        QCOMPARE(z.fileId,file);
        QCOMPARE(titles("Books"), QStringList({"Z","C","B"}));
        catalog.reorderWork(z.workId,b.workId,catalog.generation());
        QCOMPARE(titles("Books"), QStringList({"C","B","Z"}));
        QCOMPARE(titles("Fiction"), QStringList({"A"}));
        catalog.moveWorks({z.workId},fiction.id,catalog.generation());
        QCOMPARE(titles("Books"), QStringList({"C","B"}));
        QCOMPARE(titles("Fiction"), QStringList({"Z","A"}));
        catalog.reorderWork(z.workId,catalog.books().last().workId,catalog.generation());
        QCOMPARE(titles("Fiction"), QStringList({"A","Z"}));
        QCOMPARE(titles("Books"), QStringList({"C","B"}));
        catalog.moveWorks({z.workId},home.id,catalog.generation());
        QCOMPARE(titles("Books"), QStringList({"Z","C","B"}));
        QCOMPARE(catalog.books().size(),4);
        QCOMPARE(catalog.books().first().path,z.path);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.shiftCollection("Books",1,catalog.generation()));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.shiftCollection("Fiction",-1,catalog.generation()));
    }

    void manualOrder()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("order.library");
        Catalog::create(root);
        Catalog catalog(root);
        for (const QString name : {"1","2","3","4","5","6"}) {
            auto path = temp.filePath(name + ".pdf");
            QFile f(path);
            QVERIFY(f.open(QFile::WriteOnly));
            f.write("%PDF-1.7");
            f.close();
            catalog.importFile({path, name.toInt() < 4 ? "A" : name});
        }
        const auto books = catalog.books();
        QCOMPARE(books.size(),6);
        const auto first = books[3].workId;
        const auto third = books[5].workId;
        const auto before = catalog.generation();
        catalog.reorderWork(first,third,before);
        QCOMPARE(catalog.generation(),before+1);
        const auto after = Catalog(root).books();
        QCOMPARE(after[3].workId,books[4].workId);
        QCOMPARE(after[4].workId,third);
        QCOMPARE(after[5].workId,first);
        QCOMPARE(after[0].revision,books[0].revision);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.reorderWork(first,third,before));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.reorderWork(first,books[0].workId,before+1));
        catalog.reorderWork(first,first,before+1);
        QCOMPARE(catalog.generation(),before+1);
        catalog.shiftCollection("A",-3,before+1);
        QCOMPARE(catalog.collections().first().name,"Books");
        QCOMPARE(catalog.collections()[1].name,"A");
        QCOMPARE(catalog.collections()[2].name,"4");
        QCOMPARE(catalog.books()[2].workId,first);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.shiftCollection("A",-1,before+2));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.shiftCollection("A",2,before+1));
        // A mixed selection moves only incoming books, once, to the front.
        const auto section = catalog.collections()[1].id;
        const auto other = books[0].workId;
        const auto another = books[1].workId;
        catalog.moveWorks({first,other,other},section,catalog.generation());
        catalog.moveWorks({another,other},section,catalog.generation());
        const auto mixed = catalog.books();
        QCOMPARE(mixed.size(),6);
        QCOMPARE(mixed[0].workId,another);
        QCOMPARE(mixed[1].workId,other);
        QCOMPARE(mixed[2].workId,books[4].workId);
        QCOMPARE(mixed[4].workId,first);

        // Single imports go to the front without undoing manual order.
        for (const QString name : {"Alpha", "Zulu"}) {
            QFile file(temp.filePath(name + ".pdf"));
            QVERIFY(file.open(QFile::WriteOnly));
            file.write("%PDF-1.7");
            file.close();
            catalog.importFile({file.fileName(), "A"});
        }
        const auto imported = Catalog(root).books();
        QCOMPARE(imported.size(), 8);
        QCOMPARE(imported[0].title, "Zulu");
        QCOMPARE(imported[1].title, "Alpha");
        QCOMPARE(imported[2].workId, another);
        QCOMPARE(imported[6].workId, first);
        QCOMPARE(imported[7].workId, books[2].workId);
    }

    void migratedShelf()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("portable.library");
        const auto first = temp.filePath("Z.epub");
        const auto second = temp.filePath("A.pdf");
        writeBook(first);
        QFile pdf(second);
        QVERIFY(pdf.open(QIODevice::WriteOnly));
        pdf.write("%PDF");
        pdf.close();
        const auto id = Catalog::create(root);
        QString preferred;
        {
            Catalog catalog(root);
            const auto original = catalog.importFile({first, "Fiction"});
            preferred = catalog.importFile({second, "Fiction", catalog.books().front().editionId});
            QVERIFY(!original.isEmpty());
        }
        execute(root,"UPDATE work SET preferred_file='" + preferred + "',series='Cycle',sequence='10.5',"
                     "position=10,tags='[\"fantasy\"]',cover_path='attachments/covers/../../catalog.sqlite'");
        execute(root,"INSERT INTO file_origin SELECT id,'Fiction/Cycle/10.5.pdf','{}' FROM book_file "
                     "WHERE original_name='A.pdf'");
        execute(root,"INSERT INTO progress(file_id,source,locator,observed_at) SELECT file_id,'viewer','epubcfi(/8/2)','2027-01-10T00:00:00Z' FROM progress");
        Catalog reopened(root);
        QCOMPARE(reopened.id(), id);
        const auto snapshot = reopened.snapshot();
        QVERIFY(snapshot);
        QCOMPARE(snapshot->generation, reopened.generation());
        QCOMPARE(snapshot->sections.last().name, "Fiction");
        QVERIFY(!reopened.snapshot(snapshot->generation));
        const auto &items = snapshot->books;
        QCOMPARE(items.size(), 2);
        QCOMPARE(items[0].fileId, preferred);
        QCOMPARE(items[0].originalPath, "Fiction/Cycle/10.5.pdf");
        QCOMPARE(items[0].sequence, "10.5");
        QCOMPARE(items[0].series, "Cycle");
        QVERIFY(items[0].coverPath.isEmpty());
        QCOMPARE(items[1].locator, "epubcfi(/8/2)");
    }

    void retryAndRelocation()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath("First library.library");
        const auto other = temp.filePath("Relocated #1.library");
        const auto source = temp.filePath("Copy.EPUB");
        writeBook(source);
        const auto id = Catalog::create(root);
        execute(root,"INSERT INTO pending_release VALUES ('next','Сонце',3)");
        const Import request{source, "Fantasy", {}, "next", 3};
        QString file, relative;
        {
            Catalog catalog(root);
            auto conflict = request;
            conflict.releaseRevision = 2;
            QVERIFY_THROWS_EXCEPTION(std::runtime_error,catalog.importFile(conflict));
            QVERIFY(catalog.books().isEmpty());
            execute(root, "SELECT count(*) FROM pending_release WHERE id='next'", 1);
            file = catalog.importFile(request);
            execute(root, "SELECT count(*) FROM pending_release", 0);
            QCOMPARE(catalog.importFile(request), file);
            const auto list = catalog.books();
            QCOMPARE(list.size(), 1);
            const auto &book = list.front();
            QVERIFY(book.workId != book.editionId && book.editionId != file);
            QCOMPARE(book.title, QStringLiteral("Сонце"));
            QCOMPARE(book.author, "A. Author");
            QCOMPARE(book.locator, "epubcfi(/6/4)");
            QCOMPARE(readEpub(book.path,true).cover,"art");
            relative = QDir(root).relativeFilePath(book.path);
            QCOMPARE(relative, "books/" + file.left(2) + "/" + file + ".epub");
            QVERIFY(QFileInfo(source).isFile());
            QVERIFY(!QFile::exists(root + "/Books"));
        }
        QVERIFY(QDir().rename(root,other));
        Catalog reopened(other);
        QCOMPARE(reopened.id(), id);
        QCOMPARE(reopened.filePath(file), other + "/" + relative);
        QCOMPARE(reopened.importFile(request), file);
        QCOMPARE(reopened.books().front().locator,"epubcfi(/6/4)");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,Catalog::create(other));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,Catalog{root});
        QVERIFY(!QFileInfo::exists(root));
    }

    void rejectsRedirectedStorage()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("Safe.library");
        Catalog::create(root);
        Catalog catalog(root);
        QDir outside(temp.filePath("outside"));
        QVERIFY(QDir().mkdir(outside.path()));
        QVERIFY(QDir(root).rmdir("books"));
        QVERIFY(QFile::link(outside.path(), root + "/books"));
        QFile file(temp.filePath("Sample.pdf"));
        QVERIFY(file.open(QFile::WriteOnly));
        QVERIFY(file.write("book") > 0);
        file.close();
        const Import request{file.fileName(), "Books"};
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, catalog.importFile(request));
        QVERIFY(outside.isEmpty());
        QVERIFY(catalog.books().isEmpty());
        QVERIFY(QFile::remove(root + "/books"));
        QVERIFY(!catalog.importFile(request).isEmpty());
    }

    void variantsAndAmbiguousNames()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("Bookshelf.library");
        Catalog::create(root);
        QDir dir(temp.path());
        QVERIFY(dir.mkdir("first") && dir.mkdir("second"));
        auto a = dir.filePath("first/book.pdf");
        auto b = dir.filePath("second/book.pdf");
        auto c = dir.filePath("first/book.cbz");
        for(const auto &name : {a,b,c}) {
            QFile file(name);
            QVERIFY(file.open(QFile::WriteOnly));
            QVERIFY(file.write("bytes") > 0);
        }
        Catalog library(root);
        const auto first = library.importFile({a, "Fantasy"});
        const auto one = library.books().first();
        library.importFile({b,"Fantasy"});
        library.importFile({c,"Fantasy",one.editionId});
        const auto books = library.books();
        QCOMPARE(books.size(),3);
        QCOMPARE(std::count_if(books.begin(),books.end(),[&](const auto &book){
            return book.workId == one.workId && book.editionId == one.editionId;
        }),2);
        QFile source(a);
        QVERIFY(source.open(QFile::WriteOnly));
        source.write("changed");
        source.close();
        const Import retry{a,"Fantasy"};
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,library.importFile(retry));
        QVERIFY(QFile::remove(library.filePath(first)));
        QVERIFY(library.filePath(first).isEmpty());
        QCOMPARE(library.books().size(),3);
    }

    void refusesBrokenInput()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("Sample.library");
        Catalog::create(root);
        QFile damaged(temp.filePath("damaged.epub"));
        QVERIFY(damaged.open(QFile::WriteOnly));
        damaged.write("not an epub");
        damaged.close();
        {
            Catalog library(root);
            const Import request{damaged.fileName(),"Fantasy"};
            QVERIFY_THROWS_EXCEPTION(std::runtime_error,library.importFile(request));
            QVERIFY(library.books().isEmpty());
        }
        execute(root,"PRAGMA user_version=999");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,Catalog{root});
    }
};
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 4 && app.arguments().at(1) == "--publish") {
        Catalog catalog(app.arguments().at(2));
        catalog.importFile(releaseImport(app.arguments().at(3)));
        std::_Exit(0);
    }
    if (argc == 3 && app.arguments().at(1) == "--cover") {
        const auto root = app.arguments().at(2);
        Catalog db(root);
        const auto book = db.books().first();
        Curation editor(root,false);
        QImage pixel(12,20,QImage::Format_RGB32);
        pixel.fill(Qt::red);
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        if (!pixel.save(&buffer,"PNG")) return 1;
        const auto art = CoverImage::decode(buffer.data(),"local");
        editor.stage(art);
        QJsonObject args{{"library_id",db.id()},{"work_id",book.workId},{"expected_revision",book.revision},
                         {"patch",QJsonObject{{"cover",art.key()}}}};
        args["preview_token"] = editor.call("update_metadata",args)["preview_token"];
        args["request_id"] = "crash";
        editor.call("update_metadata",args);
        return 0;
    }
    CatalogTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "main.moc"
