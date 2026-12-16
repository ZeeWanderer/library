#include "session.h"
#include "../epub_fixture.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QImage>
#include <QBuffer>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <sys/file.h>

import library.booksources;
import library.catalog;
import library.epub;
import library.coverimage;

class McpTest final : public QObject {
    Q_OBJECT
private slots:
    void sources()
    {
        const auto missing = BookSources::parse("editions",
            {{"size",1},{"entries",Array{Object{{"key","/books/OL81M"},{"title","No ISBN"}}}}},0);
        QCOMPARE(missing["items"][0]["edition"],"OL81M");
        QVERIFY(!missing["items"][0].toObject().contains("isbn"));
        const Object edition{{"key","/books/OL81M"},{"title","Novel"},{"covers",Array{-1,55,55,89}},
                             {"publishers",Array{"Avon"}},{"works",Array{Object{{"key","/works/OL53W"}}}}};
        // An unusable record must not hide a later complete edition.
        Array editions{Object{{"key","/books/OL80M"},{"covers",Array{55}}}};
        for (int i=0; i<48; ++i) editions.append(Object{{"key","/books/OL82M"},{"title","No cover"}});
        editions.append(edition);
        const auto gallery = BookSources::parse("covers",{{"size",51},{"entries",editions}},0);
        QCOMPARE(gallery["items"].toArray().size(),2);
        QCOMPARE(gallery["items"][0]["cover_id"],55);
        QCOMPARE(gallery["items"][1]["cover_id"],89);
        QCOMPARE(gallery["items"][1]["publisher"],"Avon");
        QCOMPARE(gallery["items"][1]["work"],"OL53W");
        QCOMPARE(gallery["next_offset"],50);
        const auto crossref = BookSources::parse("crossref",Object{{"message",
            Object{{"total-results",8},{"items",Array{Object{{"title",Array{"Example"}},
                {"published",Object{{"date-parts",Array{Array{2024,3}}}}}}}}}}},0);
        QCOMPARE(crossref["items"][0]["published"],"2024-03");
        QCOMPARE(crossref["next_offset"],6);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,BookSources::search("editions","../outside"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,CoverImage::decode("not an image","file"));
    }

    void artwork()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("art.library");
        const auto library = Catalog::create(root);
        Catalog catalog(root);
        const auto path = tmp.filePath("one.epub");
        QImage art(600,800,QImage::Format_RGB32);
        art.fill(Qt::blue);
        QBuffer data;
        QVERIFY(data.open(QIODevice::WriteOnly));
        QVERIFY(art.save(&data,"PNG"));
        writeBook(path,data.data(),false,"<dc:identifier>urn:isbn:0-306-40615-2</dc:identifier>");
        const auto file = catalog.importFile({path,"Fiction"});
        const auto book = catalog.books().first();
        const Object details{{"work_id",book.workId},{"include_quality",true}};
        Session server(root);
        auto result = server.call("inspect_book",details);
        const auto quality = result["files"][0]["quality"].toObject();
        QCOMPARE(result["files"][0]["import_order"].toInt(),1);
        QCOMPARE(quality["epub"]["isbn"],"9780306406157");
        QVERIFY(quality["matches_import"].toBool());
        QCOMPARE(quality["epub"]["images"].toInt(),1);
        QCOMPARE(quality["epub"]["declared_cover_bytes"].toInt(),data.size());
        const auto hash = QString::fromLatin1(QCryptographicHash::hash(data.data(),QCryptographicHash::Sha256).toHex());
        const auto dir = root + "/cache/cover-candidates/";
        QVERIFY(QDir().mkpath(dir));
        const Object local{{"candidate_sha256",hash}};
        QFile candidate(dir + hash);
        QVERIFY(candidate.open(QIODevice::WriteOnly));
        QCOMPARE(candidate.write(data.data()),data.size());
        candidate.close();
        QCOMPARE(server.call("preview_cover",local)["sha256"],hash);
        QVERIFY(candidate.rename(dir + QString(64,'0')));
        server.call("preview_cover",{{"candidate_sha256",QString(64,'0')}},true);
        QVERIFY(candidate.link(dir + hash));
        server.call("preview_cover",local,true);
        server.call("preview_cover",{{"candidate_sha256",QString(64,'.')}},true);
        server.call("preview_cover",{{"candidate_sha256",hash},{"cover_id",1}},true);
        const Object options{{"work_id",book.workId},{"file_id",file},{"max_edge",400}};
        const auto preview = server.rpc("tools/call",{{"name","preview_cover"},{"arguments",options}})["result"].toObject();
        QCOMPARE(preview["content"][1]["type"],"image");
        QCOMPARE(preview["structuredContent"]["height"],400);
        const auto key = preview["structuredContent"]["sha256"];
        Object args{{"library_id",library},{"work_id",book.workId},{"expected_revision",book.revision},
                    {"patch",Object{{"cover",key},{"title","New title"}}}};
        auto proposed = server.call("update_metadata",args);
        QCOMPARE(proposed["file_changes"][0]["action"],"replace_epub_cover");
        QCOMPARE(proposed["file_changes"][0]["file_id"],file);
        QCOMPARE(proposed["file_changes"][0]["format"],"png");
        QCOMPARE(readEpub(book.path,true).cover,data.data());
        QVERIFY(!catalog.books().first().customCover);
        args["preview_token"] = proposed["preview_token"];
        args["request_id"] = "cover-apply";
        Session other(root);
        other.call("update_metadata",args,true);
        QFile reading(book.path);
        QVERIFY(reading.open(QIODevice::ReadOnly));
        QCOMPARE(::flock(reading.handle(),LOCK_SH | LOCK_NB),0);
        server.call("update_metadata",args,true);
        reading.close();
        const auto saved = server.call("update_metadata",args);
        QCOMPARE(other.call("update_metadata",args),saved);
        auto updated = catalog.books().first();
        QVERIFY(updated.customCover);
        QVERIFY(updated.coverPath.isEmpty());
        QCOMPARE(updated.title,"New title");
        QCOMPARE(updated.revision,book.revision+1);
        QVERIFY(updated.coverKey != book.coverKey);
        QCOMPARE(readEpub(path,true).cover,data.data());
        const auto replaced = readEpub(updated.path,true).cover;
        QCOMPARE(QImage::fromData(replaced).height(),400);
        QVERIFY(QDir(root + "/attachments/covers").entryList(QDir::AllEntries|QDir::NoDotAndDotDot).isEmpty());
        QVERIFY(!QFileInfo::exists(root + "/.publish-pending.json"));
        result = server.call("inspect_book",details);
        QCOMPARE(result["custom_cover"].toObject()["sha256"],proposed["file_changes"][0]["sha256"]);
        QCOMPARE(result["custom_cover"].toObject()["storage"],"epub");
        QCOMPARE(result["files"][0]["quality"]["epub"]["images"],1);
        QCOMPARE(result["files"][0]["quality"]["matches_import"],false);
        QCOMPARE(result["files"][0]["quality"]["current_sha256"],result["custom_cover"].toObject()["epub_sha256"]);
        QCOMPARE(server.call("preview_cover",{{"work_id",book.workId}})["sha256"],result["custom_cover"].toObject()["sha256"]);
        server.call("preview_cover",{{"work_id",book.workId},{"file_id","wrong"}},true);
        const Object reset{{"library_id",library},{"work_id",book.workId},{"expected_revision",updated.revision},
                           {"patch",Object{{"cover","reset"}}}};
        server.call("update_metadata",reset,true);

        Object dataPatch{{"edition_id",book.editionId},{"isbn","0-306-40615-2"},
                         {"openlibrary_work","OL123W"},{"openlibrary_edition","OL75M"},{"publisher","A press"}};
        auto edit = reset;
        edit["patch"] = Object{{"bibliography",dataPatch}};
        server.call("update_metadata",server.preview("update_metadata",edit));
        const auto info = server.call("inspect_book",details)["files"][0]["bibliography"].toObject();
        QCOMPARE(info["publisher"],"A press");
        QCOMPARE(info["isbn"],"9780306406157");
        QCOMPARE(catalog.books().first().lookupId,"OL75M");
        edit["expected_revision"] = updated.revision + 1;
        for (const Object bad : {Object{{"edition_id","other"},{"isbn","9780306406157"}},
                                 Object{{"edition_id",book.editionId},{"isbn","9780306406158"}},
                                 Object{{"edition_id",book.editionId},{"openlibrary_work","OL123M"}}}) {
            edit["patch"] = Object{{"bibliography",bad}};
            server.call("update_metadata",edit,true);
        }
        edit["patch"] = Object{{"bibliography",Object{{"edition_id",book.editionId},{"publisher",""}}}};
        server.call("update_metadata",server.preview("update_metadata",edit));
        const auto merged = server.call("inspect_book",details)["files"][0]["bibliography"].toObject();
        QVERIFY(!merged.contains("publisher"));
        QCOMPARE(merged["isbn"],"9780306406157");
        QCOMPARE(readEpub(book.path,true).cover,replaced);
    }

    void sharedShelfCover()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("library");
        const auto library = Catalog::create(root);
        Catalog db(root);
        Curation editor(root,false);
        for (auto title : {"A.pdf","B.pdf"}) {
            QFile file(tmp.filePath(title));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(title);
            file.close();
            db.importFile({file.fileName(),"Books"});
        }
        auto replace = [&](const Book &book, Qt::GlobalColor color) {
            QImage pixel(12,20,QImage::Format_RGB32);
            pixel.fill(color);
            QBuffer buffer;
            buffer.open(QIODevice::WriteOnly);
            QVERIFY(pixel.save(&buffer,"PNG"));
            const auto art = CoverImage::decode(buffer.data(),"local");
            editor.stage(art);
            Object args{{"library_id",library},{"work_id",book.workId},{"expected_revision",book.revision},
                         {"patch",Object{{"cover",art.key()}}}};
            const auto plan = editor.call("update_metadata",args);
            QCOMPARE(plan["file_changes"][0]["action"],"shelf_only");
            args["preview_token"] = plan["preview_token"];
            args["request_id"] = QUuid::createUuid().toString();
            editor.call("update_metadata",args);
        };
        replace(db.books().first(),Qt::red);
        replace(db.books().last(),Qt::red);
        const auto shared = db.books().first().coverPath;
        QVERIFY(!shared.isEmpty());
        QCOMPARE(db.books().last().coverPath,shared);
        replace(db.books().first(),Qt::blue);
        QVERIFY(QFileInfo::exists(shared));
        replace(db.books().last(),Qt::blue);
        QVERIFY(!QFileInfo::exists(shared));
        QVERIFY(QFileInfo::exists(db.books().first().coverPath));
    }

    void projections()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("sample");
        Catalog::create(root);
        Catalog catalog(root);
        for (const auto &name : {"North.epub","South.epub","West.epub"}) {
            const auto path = tmp.filePath(name);
            writeBook(path,name);
            catalog.importFile({path,QString::fromLatin1(name) == "West.epub" ? "West" : "East"});
        }
        Session reader(root,true);
        const auto recent = reader.call("search_library",{{"order","recent"},{"limit",1}});
        QCOMPARE(recent["items"][0]["collection"].toString(),"West");
        const auto page = reader.call("search_library",{{"fields",Array{}},{"limit",2}});
        QCOMPARE(page["total"].toInt(),3);
        QCOMPARE(page["next_offset"].toInt(),2);
        const auto hits = page["items"].toArray();
        QCOMPARE(hits.size(),2);
        QCOMPARE(hits[0].toObject().keys(),QStringList({"revision","title","work_id"}));
        const auto first = hits[0]["work_id"], second = hits[1]["work_id"];
        const auto batch = reader.call("inspect_book",{{"work_ids",Array{second,first}}});
        QCOMPARE(batch["items"].toArray().size(),2);
        QCOMPARE(batch["items"][0]["work_id"],second);
        QCOMPARE(batch["items"][1]["work_id"],first);
        const auto file = batch["items"][0]["files"][0].toObject();
        QVERIFY(file.contains("edition_id") && file.contains("file_id"));
        QVERIFY(!file.contains("progress") && !file.contains("metadata"));
        QVERIFY(!batch["items"][0].toObject().contains("notes"));
        const auto section = batch["items"][0]["section_id"];
        const auto subset = reader.call("search_library",{{"section_id",section},{"offset",1},{"limit",1},
             {"needs_review",false},{"fields",Array{"needs_review","preferred_file","position","section_id"}}});
        QCOMPARE(subset["total"].toInt(),2);
        QVERIFY(subset["next_offset"].isNull());
        QCOMPARE(subset["items"][0]["work_id"],second);
        QCOMPARE(subset["items"][0]["section_id"],section);
        QCOMPARE(subset["items"][0]["needs_review"],QJsonValue(false));
        QVERIFY(subset["items"][0].toObject().contains("preferred_file"));
        QVERIFY(!subset["items"][0].toObject().contains("collection"));
        QCOMPARE(reader.call("search_library",{{"needs_review",true}})["total"].toInt(),0);
        QCOMPARE(reader.call("search_library",{{"query","north.EPUB"}})["total"].toInt(),1);
        const auto text = reader.call("search_library",{{"query","СОНЦЕ"},{"offset",1},{"limit",1}});
        QCOMPARE(text["total"].toInt(),3);
        QCOMPARE(text["items"][0]["work_id"],second);
        QCOMPARE(text["next_offset"].toInt(),2);
        const auto beyond = reader.call("search_library",{{"offset",4}});
        QCOMPARE(beyond["total"].toInt(),3);
        QVERIFY(beyond["items"].toArray().isEmpty());
        reader.call("search_library",{{"fields",Array{"notes"}}},true);
        reader.call("inspect_book",{},true);
        reader.call("inspect_book",{{"work_ids",Array{}}},true);
        reader.call("inspect_book",{{"work_id",first},{"work_ids",Array{second}}},true);
        reader.call("inspect_book",{{"work_ids",Array{first,"missing"}}},true);
        Array large;
        for (int i = 0; i < 11; ++i) large.append(first);
        reader.call("inspect_book",{{"work_ids",large}},true);
    }

    void protocol()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("Shelf #1.library");
        const auto library = Catalog::create(root);
        const auto path = tmp.filePath("Sample.epub");
        writeBook(path);
        Catalog catalog(root);
        const auto file = catalog.importFile({path,"First"});
        const auto book = catalog.books().first();
        Object details{{"work_id",book.workId}};
        const auto generation = catalog.generation();
        {
            Session ro(root,true);
            QCOMPARE(ro.rpc("tools/list").value("result")["tools"].toArray().size(),6);
            ro.call("update_metadata",{},true);
            ro.call("manage_collections",{{"patch",Object{{"name","Bad"}}}},true);
            QVERIFY(!ro.call("inspect_book",details)["files"].toArray().first().toObject().contains("progress"));
        }
        Session a(root);
        QCOMPARE(a.rpc("tools/list").value("result")["tools"].toArray().size(),9);
        QCOMPARE(a.call("search_library",{{"query","СОНЦЕ"}})["total"].toInt(),1);
        a.call("search_library",{{"limit",0}},true);
        const auto create = a.preview("manage_collections",{{"library_id",library},{"expected_revision",generation},
                                           {"patch",Object{{"name","Second"},{"position",20}}}});
        QCOMPARE(catalog.generation(),generation);
        const auto created = a.call("manage_collections",create);
        const auto second = created.value("section_id");
        QCOMPARE(catalog.collections().first().name,"Books");
        QCOMPARE(catalog.collections()[1].name,"Second");
        const auto home = a.call("manage_collections",{})["items"].toArray().first().toObject();
        QCOMPARE(home["name"].toString(),"Books");
        QCOMPARE(home["works"].toInt(),0);
        a.call("manage_collections",{{"library_id",library},{"section_id",home["section_id"]},
               {"expected_revision",home["revision"]},{"patch",Object{{"name","Renamed"}}}},true);
        QCOMPARE(a.call("manage_collections",{{"limit",1}})["next_offset"].toInt(),1);
        Object patch{{"library_id",library},{"expected_revision",1},{"work_id",book.workId},
                     {"patch",Object{{"section_id",second},{"sequence","10.5"},{"tags",Array{"cycle"}},
                                     {"notes","my private note"},{"release_watch","yes"}}}};
        auto bad = patch;
        bad["patch"] = Object{{"preferred_file","missing"}};
        a.call("update_metadata",bad,true);
        bad["patch"] = Object{{"file_path","outside"}};
        a.call("update_metadata",bad,true);
        bad["patch"] = Object{{"tags",Array{15}}};
        a.call("update_metadata",bad,true);
        bad = patch;
        bad["library_id"] = "wrong";
        a.call("update_metadata",bad,true);
        auto apply = a.preview("update_metadata",patch);
        auto stale = a.preview("update_metadata",patch);
        auto tampered = apply;
        tampered["patch"] = Object{{"title","Changed"}};
        a.call("update_metadata",tampered,true);
        const auto updated = a.call("update_metadata",apply);
        QCOMPARE(updated["revision"].toInt(),2);
        {
            Session b(root);
            QCOMPARE(b.call("update_metadata",apply),updated);
            b.call("update_metadata",tampered,true);
            b.call("update_metadata",stale,true);
        }
        QCOMPARE(catalog.books().front().section,"Second");
        QCOMPARE(catalog.books().front().sequence,"10.5");
        const auto search = a.call("search_library",{{"tag","cycle"}});
        QCOMPARE(search["total"].toInt(),1);
        QCOMPARE(a.call("search_library",{{"query","CYCLE"}})["total"].toInt(),1);
        QCOMPARE(a.call("search_library",{{"tag","cycl"}})["total"].toInt(),0);
        QVERIFY(!search["items"].toArray().first().toObject().contains("notes"));
        details["include_notes"] = true;
        details["include_progress"] = true;
        const auto detail = a.call("inspect_book",details);
        QCOMPARE(detail["notes"].toString(),"my private note");
        QCOMPARE(detail["files"].toArray().first()["progress"].toArray().first()["locator"].toString(),"epubcfi(/6/4)");
        QCOMPARE(a.call("list_release_watches",{{"scope","books"},{"watch","yes"}})["total"].toInt(),1);

        Object release{{"library_id",library},{"expected_revision",catalog.generation()},
                       {"patch",Object{{"title","Сонце"},{"kind","novel"},{"release_date","2027-04"},
                                       {"source_url","https://example.org/book"},{"last_checked","2026-12-14"}}}};
        const auto recorded = a.call("update_releases",a.preview("update_releases",release));
        const auto pending = a.call("list_release_watches")["items"].toArray().first().toObject();
        QCOMPARE(pending["timing"].toString(),"imprecise");
        const auto releaseId = recorded["release_id"];
        Object match{{"library_id",library},{"expected_revision",1},{"release_id",releaseId},
                     {"work_id",book.workId},{"work_revision",2},{"file_id",file},
                     {"edition_id",book.editionId},{"kind","novella"}};
        a.call("reconcile_holdings",match,true);
        match["kind"] = "novel";
        const auto complete = a.preview("reconcile_holdings",match);
        QCOMPARE(a.call("list_release_watches")["total"].toInt(),1);
        a.call("reconcile_holdings",complete);
        a.call("reconcile_holdings",complete);
        QCOMPARE(a.call("list_release_watches")["total"].toInt(),0);
        const auto acquired = a.call("inspect_book",details)["files"].toArray().first()["acquisitions"].toArray();
        QCOMPARE(acquired.size(),1);
        QCOMPARE(acquired.first()["release_id"],releaseId);
        QCOMPARE(catalog.generation(),generation+4);
        const auto fileBack = a.preview("update_metadata",{{"library_id",library},
            {"work_id",book.workId},{"expected_revision",2},
            {"patch",Object{{"section_id",home["section_id"]},{"position",0}}}});
        QCOMPARE(catalog.generation(),generation+4);
        a.call("update_metadata",fileBack);
        QCOMPARE(catalog.books().front().section,"Books");
        QCOMPARE(catalog.collections().first().id,home["section_id"].toString());
        QCOMPARE(a.call("manage_collections",{})["items"].toArray().first()["works"].toInt(),1);
        a.call("manage_collections",{{"library_id",library},{"section_id",home["section_id"]},
               {"expected_revision",home["revision"]},{"patch",Object{{"position",40}}}},true);
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc,argv);
    McpTest test;
    return QTest::qExec(&test,QStringList{"mcp-test"});
}
#include "main.moc"
