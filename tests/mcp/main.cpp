#include "catalog.h"
#include "../epub_fixture.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using Object = QJsonObject;
using Array = QJsonArray;

class Session {
    QProcess server;
    int serial = 0;
public:
    Session(QString root, bool readOnly = false)
    {
        QStringList args{"--mcp",root};
        if (readOnly)
            args << "--read-only";
        server.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        server.start(QCoreApplication::arguments().at(1),args);
        if (!server.waitForStarted() ||
            rpc("initialize",{{"protocolVersion","2025-11-25"}})["result"].toObject()["protocolVersion"] != "2025-11-25")
            qFatal("Failed to initialize MCP");
        server.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
    }
    ~Session()
    {
        server.closeWriteChannel();
        if (!server.waitForFinished(3000) || server.exitCode() != 0)
            qFatal("Server failed to stop on EOF");
    }
    Object rpc(QString method, Object params = {})
    {
        Object request{{"jsonrpc","2.0"},{"id",++serial},{"method",method},{"params",params}};
        server.write(QJsonDocument(request).toJson(QJsonDocument::Compact)+'\n');
        while (!server.canReadLine())
            if (!server.waitForReadyRead(3000))
                qFatal("Server did not respond");
        auto response = QJsonDocument::fromJson(server.readLine()).object();
        if (response["id"] != serial)
            qFatal("Invalid protocol output");
        return response;
    }
    Object call(QString name, Object args = {}, bool expectError = false)
    {
        const auto response = rpc("tools/call",{{"name",name},{"arguments",args}});
        const auto result = response["result"].toObject();
        if (result.isEmpty() || result["isError"].toBool() != expectError)
            qFatal("%s",QJsonDocument(response).toJson().constData());
        const auto text = result["content"].toArray().first()["text"].toString();
        if (!expectError && QJsonDocument::fromJson(text.toUtf8()).object() != result["structuredContent"].toObject())
            qFatal("The JSON text fallback differs from the structured result");
        return result["structuredContent"].toObject();
    }
    Object preview(QString name, Object args)
    {
        const auto result = call(name,args);
        if (!result.contains("preview_token") || !result["file_changes"].toArray().isEmpty())
            qFatal("Expected a catalog-only preview");
        args["preview_token"] = result["preview_token"];
        args["request_id"] = QUuid::createUuid().toString();
        return args;
    }
};

class McpTest final : public QObject {
    Q_OBJECT
private slots:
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
            QCOMPARE(ro.rpc("tools/list").value("result")["tools"].toArray().size(),4);
            ro.call("update_metadata",{},true);
            ro.call("manage_collections",{{"patch",Object{{"name","Bad"}}}},true);
            QVERIFY(!ro.call("inspect_book",details)["files"].toArray().first().toObject().contains("progress"));
        }
        Session a(root);
        QCOMPARE(a.rpc("tools/list").value("result")["tools"].toArray().size(),7);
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
