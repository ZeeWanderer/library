#include "desktopinstance.h"
#include "reader.h"
#include "shelf.h"
#include "../epub_fixture.h"
#include "../mcp/session.h"
#include <QDBusConnectionInterface>
#include <QDBusReply>
#include <QGuiApplication>
#include <QNetworkProxy>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>

class ConcurrentTest final : public QObject {
    Q_OBJECT

    static void launch(QProcess &process, const QStringList &arguments)
    {
        process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process.start(QCoreApplication::arguments().at(1),arguments);
        QVERIFY(process.waitForStarted());
    }

    static void forward(const QStringList &arguments)
    {
        QProcess other;
        launch(other,arguments);
        QTRY_COMPARE_WITH_TIMEOUT(other.state(),QProcess::NotRunning,5000);
        QCOMPARE(other.exitStatus(),QProcess::NormalExit);
        QCOMPARE(other.exitCode(),0);
    }

    static QList<uint> readers()
    {
        auto *bus = QDBusConnection::sessionBus().interface();
        QList<uint> result;
        for (const auto &name : bus->registeredServiceNames().value())
            if (name.startsWith("org.library.Reader."))
                result << bus->servicePid(name).value();
        return result;
    }

private slots:
    void reuse()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("One.library");
        const auto second = tmp.filePath("Two.library");
        Catalog::create(root);
        Catalog::create(second);
        auto *covers = new Covers;
        Shelf shelf(covers);
        QQmlApplicationEngine engine;
        engine.addImageProvider("covers",covers);
        DesktopInstance instance;
        QCOMPARE(instance.start({}),DesktopInstance::Start::Primary);
        engine.setInitialProperties({{"shelf",QVariant::fromValue(&shelf)}});
        engine.load(QUrl::fromLocalFile(QCoreApplication::arguments().at(2)));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        instance.attach(window,&shelf);
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_COMPARE(shelf.root(),root);

        // A shelf hidden while a book remains open must reappear as-is.
        window->hide();
        forward({});
        QTRY_VERIFY(window->isVisible());
        QCOMPARE(shelf.root(),root);
        window->showMinimized();
        forward({second});
        QTRY_VERIFY(window->visibility() != QWindow::Minimized);
        QTRY_COMPARE(shelf.root(),second);
    }

    void sameBook()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("Books.library");
        const auto id = Catalog::create(root);
        const auto source = tmp.filePath("Example.epub");
        writeNovel(source);
        Catalog db(root);
        const auto file = db.importFile({source,"Books"});
        const auto path = db.filePath(file);
        const auto alias = tmp.filePath("Alias.epub");
        QVERIFY(QFile::link(path,alias));
        const Object book{{"fileId",file},{"libraryId",id},{"libraryRoot",root},{"path",path}};
        const QStringList args{"--managed-reader",QString::fromUtf8(QJsonDocument(book).toJson(QJsonDocument::Compact))};
        QProcess first, second;
        auto cleanup = qScopeGuard([&] {
            for (auto *p : {&first,&second}) {
                if (p->state() == QProcess::NotRunning) continue;
                p->terminate();
                p->waitForFinished();
            }
        });
        launch(first,args);
        QTRY_VERIFY(readers().contains(first.processId()));
        forward(args);
        forward({"--reader",alias});
        QCOMPARE(readers().size(),1);
        // The standalone picker already owns a visible window. Its result
        // must come back through the event loop even for a local alias.
        {
            DesktopInstance picker;
            QSignalSpy resolved(&picker,&DesktopInstance::selectionResolved);
            picker.claimSelection(alias);
            QVERIFY(resolved.isEmpty());
            QTRY_COMPARE(resolved.size(),1);
            QVERIFY(resolved.first().first().toString().isEmpty());
            QCOMPARE(readers().size(),1);
        }
        {
            DesktopInstance picker;
            QSignalSpy resolved(&picker,&DesktopInstance::selectionResolved);
            picker.claimSelection(source);
            QTRY_COMPARE(resolved.size(),1);
            QCOMPARE(resolved.first().first().toString(),source);
            QCOMPARE(readers().size(),2);
        }
        // Independent files may have identical contents.
        launch(second,{"--reader",source});
        QTRY_VERIFY(readers().contains(second.processId()));
        QCOMPARE(readers().size(),2);
        first.kill();
        QVERIFY(first.waitForFinished());
        launch(first,args);
        QTRY_VERIFY(readers().contains(first.processId()));
        QCOMPARE(readers().size(),2);
    }

    void cancelLookup()
    {
        // A loopback proxy holds the CONNECT request open. No provider or
        // real library data is needed to check cancellation during I/O.
        QTcpServer proxy;
        QVERIFY(proxy.listen(QHostAddress::LocalHost));
        const auto original = QNetworkProxy::applicationProxy();
        const auto restore = qScopeGuard([&] { QNetworkProxy::setApplicationProxy(original); });
        QNetworkProxy::setApplicationProxy({QNetworkProxy::HttpProxy,"127.0.0.1",proxy.serverPort()});
        BookLookup lookup;
        QSignalSpy results(&lookup,&BookLookup::results);
        lookup.search("openlibrary","The Lantern",0);
        QTRY_VERIFY(proxy.hasPendingConnections());
        auto *socket = proxy.nextPendingConnection();
        QTRY_VERIFY(socket->bytesAvailable());
        lookup.cancel();
        QVERIFY(!lookup.busy());
        QTRY_COMPARE_WITH_TIMEOUT(socket->state(),QAbstractSocket::UnconnectedState,1500);
        QVERIFY(lookup.error().isEmpty());
        QVERIFY(results.isEmpty());
    }

    void renderQueue()
    {
        if (QStandardPaths::findExecutable("mutool").isEmpty()) QSKIP("Optional mutool unavailable");
        QTemporaryDir tmp;
        const auto path = tmp.filePath("Passages.epub");
        writeNovel(path,false,24,12);
        ReaderDocument book;
        book.open(path,{},{},{});
        QTRY_VERIFY(book.ready(5,2));
        QVERIFY(book.count() >= 24);
        const auto first = book.image(1);
        book.jump(11);
        book.jump(17);
        book.jump(21);
        QTRY_COMPARE(book.position(),21);
        QTRY_VERIFY(book.ready(19,2));
        QVERIFY(book.image(21) != first);
        book.jump(1);
        QTRY_COMPARE(book.position(),1);
        QCOMPARE(book.image(1),first);
        book.repaginate({390,540},{390,540},23);
        book.repaginate({450,630},{450,630},21);
        QTRY_VERIFY(book.available());
        QVERIFY(book.image(1).size() != first.size());
        book.repaginate({500,694},{500,694},19);
        QTRY_VERIFY(book.available());
        QCOMPARE(book.image(1),first);
        book.jump(17);
        QTRY_COMPARE(book.position(),17);
        QCOMPARE(book.image(17).size(),first.size());
        const auto cursor = book.location();
        const int count = book.count();
        // Moving to a denser monitor changes the raster, never the passage.
        for (const auto density : {1.25,2.0,1.0}) {
            book.repaginate({500,694},{500,694},19,density);
            QTRY_VERIFY(book.available());
            QCOMPARE(book.position(),17);
            QCOMPARE(book.location(),cursor);
            QCOMPARE(book.count(),count);
            const QSize grid = QSize(500,694)*density;
            QCOMPARE(book.image(17).size(),density == 2 ? grid : grid*2);
        }
        QVERIFY(book.error().isEmpty());
    }

    void liveEdits()
    {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("Live.library");
        const auto library = Catalog::create(root);
        const auto source = tmp.filePath("Book.epub");
        writeNovel(source);
        Catalog db(root);
        const auto file = db.importFile({source,"Novels"});
        const auto book = db.books().first();
        auto *covers = new Covers;
        Shelf shelf(covers);
        QSignalSpy problems(&shelf,&Shelf::problem);
        QQmlApplicationEngine engine;
        engine.addImageProvider("covers",covers);
        engine.setInitialProperties({{"shelf",QVariant::fromValue(&shelf)}});
        engine.load(QUrl::fromLocalFile(QCoreApplication::arguments().at(2)));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_COMPARE(shelf.selectedSection(),"Novels");
        auto *actions = window->findChild<QObject *>("bookActions");
        auto *title = window->findChild<QObject *>("bookTitle");
        auto *dialog = window->findChild<QObject *>("bookEditor");
        auto *grid = window->findChild<QObject *>("shelfGrid");
        QVERIFY(actions && title && dialog && grid);
        const auto rendered = [&] { return grid->property("model").toList().value(0).toMap(); };
        QTRY_COMPARE(rendered()["title"].toString(),book.title);
        QVERIFY(QMetaObject::invokeMethod(actions,"edit",Q_ARG(QVariant,shelf.entries().first())));
        QTRY_VERIFY(dialog->property("visible").toBool());
        title->setProperty("text","My unfinished draft");
        Session model(root);
        const auto edit = model.preview("update_metadata",{{"library_id",library},{"work_id",book.workId},
            {"expected_revision",book.revision},{"patch",Object{{"author","Edited by MCP"}}}});
        const auto generation = shelf.version();
        auto writer = QtConcurrent::run([=] {
            Catalog reader(root,Catalog::Access::Desktop,library);
            for (int i = 0; i < 12; ++i) {
                reader.saveLocation(file,"text-v1:"+QString::number(i));
                reader.setReaderMark(file,"anchor","note",QString::number(i),false);
            }
        });
        model.call("update_metadata",edit);
        writer.waitForFinished();
        QTRY_COMPARE_WITH_TIMEOUT(rendered()["author"].toString(),"Edited by MCP",2500);
        QCOMPARE(shelf.version(),generation+1);
        QCOMPARE(db.readingPosition(file).locator,"text-v1:11");
        QCOMPARE(db.readerMarks(file).first().toMap()["label"].toString(),"11");
        auto info = model.call("inspect_book",{{"work_ids",Array{book.workId}},{"include_quality",true},{"include_progress",true}});
        const auto details = info["items"][0]["files"][0];
        QVERIFY(details["quality"]["matches_import"].toBool());
        QCOMPARE(details["progress"][0]["locator"].toString(),"text-v1:11");
        // A later revision touching a different field can be merged.
        QCOMPARE(title->property("text").toString(),"My unfinished draft");
        QVERIFY(QMetaObject::invokeMethod(dialog,"save"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(db.books().first().author,"Edited by MCP");
        QCOMPARE(db.books().first().title,"My unfinished draft");
        QVERIFY(QMetaObject::invokeMethod(actions,"edit",Q_ARG(QVariant,shelf.entries().first())));
        QTRY_VERIFY(dialog->property("visible").toBool());
        title->setProperty("text","Second draft");

        const auto section = db.collections().last();
        const auto rename = model.preview("manage_collections",{{"library_id",library},{"section_id",section.id},
            {"expected_revision",section.revision},{"patch",Object{{"name","Renamed"}}}});
        model.call("manage_collections",rename);
        QTRY_COMPARE_WITH_TIMEOUT(shelf.selectedSection(),"Renamed",2500);
        QCOMPARE(rendered()["section"].toString(),"Renamed");
        // An actual collision must preserve the draft and refuse the stale write.
        const auto collision = model.preview("update_metadata",{{"library_id",library},{"work_id",book.workId},
            {"expected_revision",db.books().first().revision},{"patch",Object{{"title","Edited by MCP"}}}});
        model.call("update_metadata",collision);
        QTRY_COMPARE_WITH_TIMEOUT(rendered()["title"].toString(),"Edited by MCP",2500);
        QVERIFY(problems.isEmpty());
        QCOMPARE(title->property("text").toString(),"Second draft");
        QVERIFY(QMetaObject::invokeMethod(dialog,"save"));
        QTRY_COMPARE(problems.size(),1);
        QVERIFY(dialog->property("visible").toBool());
        QCOMPARE(title->property("text").toString(),"Second draft");
        QCOMPARE(db.books().first().title,"Edited by MCP");
    }

    void directManagedFile()
    {
        if (QStandardPaths::findExecutable("mutool").isEmpty()) QSKIP("Optional mutool unavailable");
        QTemporaryDir tmp;
        const auto root = tmp.filePath("Reader.library");
        Catalog::create(root);
        Catalog db(root);
        const auto source = tmp.filePath("Book.epub");
        writeNovel(source);
        const auto id = db.importFile({source,"Books"});
        const auto path = db.filePath(id);
        const auto alias = tmp.filePath("From Dolphin.epub");
        QVERIFY(QFile::link(path,alias));
        Covers covers;
        Shelf shelf(&covers);
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_COMPARE(shelf.root(),root);
        const auto version = shelf.version();
        ReaderDocument reader;
        reader.open(alias,{},{},{});
        QTRY_VERIFY_WITH_TIMEOUT(reader.available(),8000);
        reader.mark(1,"note","Direct open");
        reader.settle(1);
        QTRY_VERIFY(!db.readingPosition(id).locator.isEmpty());
        QCOMPARE(db.readerMarks(id).first().toMap()["label"].toString(),"Direct open");
        QCOMPARE(db.generation(),version);
    }
};

int main(int argc, char **argv)
{
    QTemporaryDir settings;
    if (!settings.isValid()) return 1;
    qputenv("XDG_CONFIG_HOME",settings.path().toUtf8());
    QGuiApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
    app.setOrganizationName("library");
    app.setApplicationName("library");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    ConcurrentTest test;
    return QTest::qExec(&test,QStringList{"concurrent-test"});
}

#include "concurrent.moc"
