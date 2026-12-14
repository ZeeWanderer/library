#include "shelf.h"
#include "wheelmotion.h"
#include "curation.h"
#include "../epub_fixture.h"

#include <QBuffer>
#include <QImageReader>
#include <QEventLoopLocker>
#include <QGuiApplication>
#include <QPainter>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QQuickTextureFactory>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <qpa/qwindowsysteminterface.h>

class ShelfTest final : public QObject {
    Q_OBJECT
public:
    QString qml;
private slots:
    void importLookupPrivacy()
    {
        QTemporaryDir temp;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        const auto root = temp.filePath("test.library");
        Catalog::create(root);
        Covers covers;
        Shelf shelf(&covers);
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        QSignalSpy imports(&shelf, &Shelf::imported);
        const QByteArray isbn = "<dc:identifier>urn:isbn:9780441478125</dc:identifier>";
        int number = 0;
        const auto book = [&](const QByteArray &ids) {
            const auto path = temp.filePath(QString::number(++number) + ".epub");
            writeBook(path, QByteArray::number(number), false, ids);
            return QUrl::fromLocalFile(path);
        };
        shelf.add({book(isbn)}, "Books");
        QTRY_VERIFY(!shelf.busy());
        shelf.add({book(isbn), book(isbn)}, "Books", true);
        QTRY_VERIFY(!shelf.busy());
        shelf.add({book("<dc:identifier>9780441478126</dc:identifier>")}, "Books", true);
        QTRY_VERIFY(!shelf.busy());
        shelf.add({book(isbn + "<dc:identifier>9780306406157</dc:identifier>")}, "Books", true);
        QTRY_VERIFY(!shelf.busy());
        shelf.add({book("<dc:identifier>0306406152</dc:identifier>")}, "Books", true);
        QTRY_VERIFY(!shelf.busy());
        shelf.add({book("<dc:identifier scheme=\"Local\">9780306406157</dc:identifier>")}, "Books", true);
        QTRY_VERIFY(!shelf.busy());
        QCOMPARE(shelf.entries().size(), 7);
        QVERIFY(imports.isEmpty());
        shelf.add({book(isbn)}, "Books", true);
        QTRY_VERIFY(!shelf.busy());
        QCOMPARE(imports.size(), 1);
        QCOMPARE(imports.first().at(1).toString(), "9780441478125");
    }

    void artwork()
    {
        // Check the resources linked into the target, including images only
        // shown while pressed or selected and at the other display density.
        // These are the intrinsic dimensions used by the controls and their
        // fixed end caps. Only the renderer chooses a backing resolution.
        const QMap<QString, QSize> vectors{
            {"book/binding", {6, 150}}, {"book/shadow", {45, 166}},
            {"book/selection-checkmark", {29, 29}}, {"book/new-banner", {58, 59}},
            {"book/selection-checkmark-fine", {29, 29}}, {"book/new-banner-fine", {58, 59}},
            {"toolbar/button", {11, 30}}, {"toolbar/button-pressed", {11, 30}},
            {"toolbar/search-button", {30, 30}}, {"toolbar/search-field", {29, 30}},
            {"toolbar/search-clear", {19, 19}}, {"toolbar/search-magnifier", {15, 15}},
            {"popover/list-frame", {11, 12}}, {"popover/divider", {42, 14}}
        };
        for (auto [name, size] : vectors.asKeyValueRange()) {
            const QImage image(":/resources/" + name + ".svg");
            QVERIFY2(!image.isNull(), qPrintable(name));
            QCOMPARE(image.size(), size);
        }
        const QImage clear(":/resources/toolbar/search-clear.svg");
        QVERIFY(qAbs(clear.pixelColor(9, 3).alpha() - 128) <= 1);
        QCOMPARE(clear.pixelColor(9, 9).alpha(), 0);
        const QMap<QString, QSize> scans{
            {"apple-panel", {1000, 1000}}, {"apple-plank", {3000, 360}},
            {"japanese-cedar", {3072, 3072}}, {"cherry", {3072, 3072}},
            {"maple-detail", {2048, 2048}}
        };
        for (auto [name, size] : scans.asKeyValueRange())
            QCOMPARE(QImageReader(":/resources/wood/" + name + ".png").size(), size);
        QVERIFY(QFile::exists(":/resources/wood/cabinet.frag.qsb"));
        QVERIFY(QFile::exists(":/resources/wood/credits.txt"));
    }

    void woodSettings()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        const auto root = temp.filePath(".library");
        Catalog::create(root);
        for (bool restart : {false, true}) {
            auto *covers = new Covers;
            Shelf shelf(covers);
            QQmlApplicationEngine engine;
            QSignalSpy warnings(&engine, &QQmlEngine::warnings);
            engine.addImageProvider("covers", covers);
            engine.setInitialProperties({{"shelf", QVariant::fromValue(&shelf)}});
            engine.load(QUrl::fromLocalFile(qml));
            QVERIFY(!engine.rootObjects().isEmpty());
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
            QVERIFY(window && QTest::qWaitForWindowExposed(window));
            shelf.open(QUrl::fromLocalFile(root));
            QTRY_VERIFY(!shelf.busy());
            auto *material = window->findChild<QQuickItem *>("woodMaterial");
            auto *menu = window->findChild<QObject *>("libraryMenu");
            auto *settings = window->findChild<QQuickItem *>("libraryButton");
            QVERIFY(material && settings && menu);
            QTRY_COMPARE(material->property("activeFinish").toString(), restart ? "cherry" : "apple");
            if (restart) {
                QVERIFY(warnings.isEmpty());
                break;
            }

            const auto click = [window](QQuickItem *item) {
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                                  item->mapToScene(item->boundingRect().center()).toPoint());
            };
            const auto apple = window->grabWindow();
            QVERIFY(apple.save("wood-apple.png"));
            for (const QString name : {"japanese-cedar", "cherry"}) {
                click(settings);
                QTRY_VERIFY(menu->property("opened").toBool());
                auto *button = visibleControl(window->contentItem(), "wood-" + name);
                QVERIFY(button);
                click(button);
                QTRY_COMPARE(material->property("activeFinish").toString(), name);
                QTRY_COMPARE(QSettings().value("shelf/wood").toString(), name);
                QTRY_VERIFY(menu->property("opened").toBool());
                button = visibleControl(window->contentItem(), "wood-" + name);
                QVERIFY(button && button->property("down").toBool());
                click(settings);
                QTRY_VERIFY(!menu->property("visible").toBool());
                const auto frame = window->grabWindow();
                QVERIFY(frame.save("wood-" + name + ".png"));
                QCOMPARE(frame.size(), apple.size());
                // Sample the header, backing, tread, shelf face, sides and rail.
                const qreal dpr = qreal(frame.width()) / window->width();
                for (const QRect rect : {QRect(220, 4, 60, 34), QRect(240, 80, 280, 100),
                                         QRect(160, 209, 300, 9), QRect(200, 221, 300, 12),
                                         QRect(1, 60, 4, 200), QRect(170, window->height()-5, 260, 4)}) {
                    const QRect pixels(rect.topLeft() * dpr, rect.size() * dpr);
                    QVERIFY2(frame.copy(pixels) != apple.copy(pixels), qPrintable(name));
                }
            }
            QVERIFY(warnings.isEmpty());
        }
    }

    void coverCache()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("test.library");
        Catalog::create(root);
        QImage cover(400,520,QImage::Format_RGB32);
        cover.fill(Qt::darkCyan);
        QBuffer png;
        QVERIFY(png.open(QIODevice::WriteOnly));
        QVERIFY(cover.save(&png,"PNG"));
        const auto file = temp.filePath("cover.epub");
        writeBook(file,png.data());
        Catalog catalog(root);
        catalog.importFile({file,"Here"});
        const auto books = catalog.books();
        const auto key = books.first().coverKey;
        QCOMPARE(key.size(),64);
        const auto cache = root + "/cache/covers-v1/";
        const auto saved = cache + key + "-100.png";
        {
            Covers provider;
            provider.setBooks(root,books);
            provider.anticipate({key,key},100);
            provider.waitForDone();
            QCOMPARE(provider.stats().warmed,1);
            QCOMPARE(provider.stats().decoded,1);
            QCOMPARE(provider.stats().written,1);
            QCOMPARE(QImage(saved).size(),QSize(100,130));
            QScopedPointer<QQuickImageResponse> hit(provider.requestImageResponse(key+"-100",{}));
            provider.waitForDone();
            QCOMPARE(provider.stats().memory,1);
            QScopedPointer<QQuickTextureFactory> texture(hit->textureFactory());
            QCOMPARE(texture->textureSize(),QSize(100,130));
            provider.anticipate({key},200);
            provider.waitForDone();
            QCOMPARE(provider.stats().decoded,2);
            QCOMPARE(provider.stats().bytes,100*130*4 + 200*260*4);
            // Reversing scroll direction can make just-cancelled art visible.
            // Each replacement must still receive a full cover.
            for (int width = 101; width < 113; ++width) {
                const auto id = key + "-" + QString::number(width);
                QScopedPointer<QQuickImageResponse> first(provider.requestImageResponse(id,{}));
                first->cancel();
                QScopedPointer<QQuickImageResponse> again(provider.requestImageResponse(id,{}));
                provider.waitForDone();
                QScopedPointer<QQuickTextureFactory> replacement(again->textureFactory());
                QVERIFY(replacement);
                QCOMPARE(replacement->textureSize().width(),width);
            }
        }
        {
            Covers provider;
            provider.setBooks(root,books);
            provider.anticipate({key},100);
            provider.waitForDone();
            QCOMPARE(provider.stats().disk,1);
            QCOMPARE(provider.stats().decoded,0);
        }
        QFile corrupt(saved);
        QVERIFY(corrupt.open(QFile::WriteOnly));
        corrupt.write("corrupt");
        corrupt.close();
        {
            Covers provider;
            provider.setBooks(root,books);
            provider.anticipate({key},100);
            provider.waitForDone();
            QCOMPARE(provider.stats().decoded,1);
            QCOMPARE(QImage(saved).size(),QSize(100,130));
        }
        QVERIFY(QDir(root+"/cache").removeRecursively());
        QVERIFY(QFile::link(temp.path(),root+"/cache"));
        Covers provider;
        provider.setBooks(root,books);
        provider.anticipate({key},100);
        provider.waitForDone();
        QCOMPARE(provider.stats().decoded,1);
        QCOMPARE(provider.stats().written,0);
        QVERIFY(!QFileInfo::exists(temp.filePath("covers-v1")));
        auto source = QFile(books.first().path);
        QVERIFY(source.open(QFile::Append));
        source.write("!");
        source.close();
        QVERIFY(key != catalog.books().first().coverKey);
    }

    void wheelCurve()
    {
        // Replay a steady stream without depending on the compositor clock.
        for (double zoom : {0.75, 1.0, 1.5}) {
            const auto step = 96.0 / zoom;
            auto curve = WheelSegment::start({0, 0}, step, zoom);
            QCOMPARE(curve.duration, 0.2);
            QCOMPARE(curve.sample(0.1).position, step / 2);
            for (int tick = 2; tick <= 16; ++tick) {
                const auto last = curve.sample(0.096);
                curve = WheelSegment::start(last, tick * step, zoom);
                QCOMPARE(curve.sample(0).position, last.position);
                QCOMPARE(curve.sample(0).velocity, last.velocity);
                if (tick > 4) {
                    // Six frames per notch. The previous OutCubic made most
                    // of the trip in a couple of frames, then all but stopped.
                    double prev = last.position;
                    for (int frame = 1; frame <= 6; ++frame) {
                        const auto y = curve.sample(frame * 0.016).position;
                        QVERIFY((y - prev) * zoom > 12 && (y - prev) * zoom < 20);
                        prev = y;
                    }
                }
            }
            QCOMPARE(curve.sample(0.201).position, 16 * step);
            QCOMPARE(curve.sample(0.201).velocity, 0.);
            QCOMPARE(WheelSegment::start({0, 0}, 5 * step, zoom).duration, 0.1);
        }
        // A fast approach to a nearby bound must never overshoot it.
        const auto edge = WheelSegment::start({80, 1800}, 94, 1);
        QCOMPARE(edge.sample(0).velocity, 1800.);
        QVERIFY(edge.duration < 0.02);
        for (int i = 0; i < 20; ++i) {
            const auto sample = edge.sample(i * 0.001);
            QVERIFY(sample.position <= 94 && sample.velocity >= 0);
        }
        QCOMPARE(edge.sample(0.02).position, 94.);
        const auto reverse = WheelSegment::start({80, 1800}, 64, 1);
        QCOMPARE(reverse.sample(0).velocity, 0.);
        QVERIFY(reverse.sample(0.05).position < 80);
    }

#ifdef Q_OS_LINUX
    void calibreLaunch()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        const auto root = temp.filePath("Books & more.library");
        Catalog::create(root);
        const auto file = temp.filePath("test.epub");
        writeBook(file, "art", false);
        Catalog catalog(root);
        Covers covers;
        Shelf shelf(&covers);
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        catalog.importFile({file, "Reading"});
        const auto book = catalog.books().first();
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        shelf.filter("Reading", "");
        QCOMPARE(shelf.entries().size(), 1);
        QVERIFY(shelf.entries().first().toMap()["isNew"].toBool());
        shelf.launch("missing");
        QVERIFY(shelf.entries().first().toMap()["isNew"].toBool());

        const auto path = qgetenv("PATH");
        const auto data = qgetenv("XDG_DATA_HOME");
        const auto restore = qScopeGuard([&] {
            qputenv("PATH", path);
            if (data.isNull()) qunsetenv("XDG_DATA_HOME");
            else qputenv("XDG_DATA_HOME", data);
        });
        QVERIFY(QDir(temp.path()).mkdir("applications"));
        QFile desktop(temp.filePath("applications/com.calibre_ebook.calibre.ebook-viewer.desktop"));
        QVERIFY(desktop.open(QIODevice::WriteOnly));
        desktop.close();
        QFile mock(temp.filePath("flatpak"));
        QVERIFY(mock.open(QIODevice::WriteOnly));
        mock.write("#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$XDG_DATA_HOME/args\"\n");
        mock.close();
        QVERIFY(mock.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        qputenv("PATH", temp.path().toUtf8());
        qputenv("XDG_DATA_HOME", temp.path().toUtf8());
        shelf.launch(book.fileId);
        QVERIFY(!shelf.entries().first().toMap()["isNew"].toBool());
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        QVERIFY(!shelf.entries().first().toMap()["isNew"].toBool());
        QVERIFY(catalog.books().first().locator.isEmpty());
        QFile args(temp.filePath("args"));
        QTRY_VERIFY(args.size() > 0);
        QVERIFY(args.open(QIODevice::ReadOnly));
        QCOMPARE(args.readAll(), "run\n--command=ebook-viewer\ncom.calibre_ebook.calibre\n"
                 + catalog.filePath(book.fileId).toUtf8() + "\n");
    }
#endif

    void alternateFileSearch()
    {
        QTemporaryDir temp;
        const auto root = temp.filePath("variants.library");
        Catalog::create(root);
        Catalog catalog(root);
        const auto first = temp.filePath("north.epub");
        const auto other = temp.filePath("south.epub");
        writeBook(first);
        writeBook(other,"second");
        catalog.importFile({first,"Fiction"});
        catalog.importFile({other,"Fiction",catalog.books().first().editionId});
        const auto files = catalog.books();
        QCOMPARE(files.size(),2);
        Covers covers;
        Shelf shelf(&covers);
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        const auto entries = shelf.entries();
        QCOMPARE(entries.size(),1);
        QCOMPARE(entries.first().toMap()["fileId"].toString(),files.first().fileId);
        shelf.filter("Books",files.last().originalPath.toUpper());
        QCOMPARE(shelf.entries(),entries);
        shelf.filter("Books","absent");
        QVERIFY(shelf.entries().isEmpty());
    }

    void newBookBaseline()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        const auto root = temp.filePath("existing.library");
        Catalog::create(root);
        const auto file = temp.filePath("existing.epub");
        writeBook(file, "art", false);
        Catalog(root).importFile({file, "Reading"});
        Covers covers;
        Shelf shelf(&covers);
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        QCOMPARE(shelf.entries().size(), 1);
        QCOMPARE(shelf.entries().first().toMap().value("isNew"), QVariant(false));
        QCOMPARE(shelf.selectedSection(), "Reading");
        shelf.filter("Books", "");
        QVERIFY(shelf.entries().isEmpty());
        Shelf reopened(&covers);
        reopened.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!reopened.busy());
        QCOMPARE(reopened.selectedSection(), "Books");
        QVERIFY(reopened.entries().isEmpty());
        const auto reading = reopened.entriesFor("Reading");
        QCOMPARE(reading.size(), 1);
        reopened.move({reading.first().toMap()["workId"].toString()}, "Books", reopened.version());
        QTRY_VERIFY(!reopened.busy());
        QCOMPARE(reopened.entries().size(), 1);
        QVERIFY(reopened.entriesFor("Reading").isEmpty());
    }

    void sizeSettings()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QSettings().setValue("shelf/zoomStep", -1);
        QSettings().setValue("shelf/interfaceStep", 1);

        // Existing 12.5-point preferences survive the upgrade. A later launch
        // must prefer the saved percentages, including an explicit reset.
        for (bool restart : {false, true}) {
            auto *covers = new Covers;
            Shelf shelf(covers);
            QQmlApplicationEngine engine;
            engine.addImageProvider("covers", covers);
            engine.setInitialProperties({{"shelf", QVariant::fromValue(&shelf)}});
            engine.load(QUrl::fromLocalFile(qml));
            QVERIFY(!engine.rootObjects().isEmpty());
            auto *window = engine.rootObjects().front();
            QCOMPARE(window->property("bookPercent").toReal(), restart ? 92.5 : 87.5);
            QCOMPARE(window->property("interfacePercent").toReal(), restart ? 100. : 112.5);
            if (!restart) {
                QVERIFY(QMetaObject::invokeMethod(window, "zoomBy", Q_ARG(double, 5.)));
                QVERIFY(QMetaObject::invokeMethod(window, "interfaceBy", Q_ARG(double, -12.5)));
            }
        }
    }

    void browse()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        auto *covers = new Covers;
        Shelf shelf(covers);
        QQmlApplicationEngine engine;
        QSignalSpy errors(&shelf, &Shelf::problem);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        engine.addImageProvider("covers", covers);
        engine.setInitialProperties({{"shelf", QVariant::fromValue(&shelf)}});
        engine.load(QUrl::fromLocalFile(qml));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        QVERIFY(window->flags().testFlag(Qt::FramelessWindowHint));
        auto *bar = window->findChild<QQuickItem *>("titleBar");
        auto *shelves = window->findChild<QQuickItem *>("bookshelf");
        auto *grid = window->findChild<QQuickItem *>("shelfGrid");
        auto *trim = window->findChild<QQuickItem *>("windowFrame");
        auto *rail = window->findChild<QQuickItem *>("frameRail");
        auto *library = window->findChild<QQuickItem *>("libraryButton");
        auto *libraryMenu = window->findChild<QObject *>("libraryMenu");
        auto *close = window->findChild<QQuickItem *>("closeButton");
        QVERIFY(bar && shelves && grid && trim && rail);
        QVERIFY(library && libraryMenu && close);
        const auto checkPadding = [&] {
            QCOMPARE(library->mapToScene({0, 0}), QPointF(7, 7));
            QCOMPARE(close->mapToScene({close->width(), close->height()}),
                     QPointF(window->width() - 7, bar->height() - 7));
        };
        QTRY_VERIFY(trim->isVisible());
        checkPadding();
        QCOMPARE(bar->x(), 0);
        QCOMPARE(bar->y(), 0);
        QCOMPARE(bar->width(), window->width());
        QCOMPARE(bar->height(), 44);
        QCOMPARE(shelves->y(), bar->y() + bar->height());
        QCOMPARE(shelves->width(), window->width() - 12);
        QCOMPARE(shelves->height(), window->height() - 44 - 6);
        QCOMPARE(rail->height(), 6);
        QCOMPARE(rail->property("depth").toReal(), 3);
        QCOMPARE(rail->mapToScene({0, 0}), QPointF(6, window->height() - 6));
        QCOMPARE(rail->width(), shelves->width());
        const auto edgesAt = [trim](int x, int y) {
            auto *handle = trim->childAt(x, y);
            return handle ? handle->property("modelData").toInt() : 0;
        };
        const auto w = window->width(), h = window->height();
        QCOMPARE(edgesAt(8, 100), int(Qt::LeftEdge));
        QCOMPARE(edgesAt(w - 8, 100), int(Qt::RightEdge));
        QCOMPARE(edgesAt(80, 6), int(Qt::TopEdge));
        QCOMPARE(edgesAt(80, 8), 0);
        QCOMPARE(edgesAt(6, 22), int(Qt::LeftEdge));
        QCOMPARE(edgesAt(w - 6, 22), int(Qt::RightEdge));
        QCOMPARE(edgesAt(9, 9), 0);
        QCOMPARE(edgesAt(w - 9, 22), 0);
        QCOMPARE(edgesAt(80, h - 12), int(Qt::BottomEdge));
        QCOMPARE(edgesAt(80, h - 13), 0);
        QCOMPARE(edgesAt(8, 6), int(Qt::LeftEdge | Qt::TopEdge));
        QCOMPARE(edgesAt(w - 8, 6), int(Qt::RightEdge | Qt::TopEdge));
        QCOMPARE(edgesAt(8, h - 8), int(Qt::LeftEdge | Qt::BottomEdge));
        QCOMPARE(edgesAt(w - 8, h - 8), int(Qt::RightEdge | Qt::BottomEdge));
        QCOMPARE(edgesAt(20, 20), 0);
        QCOMPARE(grid->property("cellHeight").toReal(), 192);
        QVERIFY(shelf.root().isEmpty());
        auto *edit = window->findChild<QQuickItem *>("selectButton");
        QVERIFY(edit);
        shelf.create(QUrl::fromLocalFile(temp.path()), ".library");
        QVERIFY(edit->isVisible() && edit->property("working").toBool());
        QVERIFY(window->grabWindow().save("loading.png"));
        QTRY_VERIFY_WITH_TIMEOUT(!shelf.busy(), 10000);
        QVERIFY(!edit->property("working").toBool());
        QCOMPARE(shelf.root(), temp.filePath(".library"));
        QCOMPARE(window->title(), "Library");
        QCOMPARE(QSettings().value("lastLibrary").toString(), shelf.root());
        const auto welcome = window->findChild<QQuickItem *>("libraryWelcome");
        QVERIFY(welcome && !welcome->isVisible());
        QCOMPARE(shelf.selectedSection(), "Books");
        QCOMPARE(shelf.collections(),QStringList{"Books"});
        QVERIFY(window->grabWindow().save("empty.png"));
        checkEmptyScroll(window, grid);
        if (QTest::currentTestFailed())
            return;
        // A click just inside either outer button should reach the control.
        QTest::mouseMove(window, QPoint(9, 22));
        QVERIFY(window->cursor().shape() != Qt::SizeHorCursor);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(9, 22));
        QTRY_VERIFY(libraryMenu->property("opened").toBool());
        checkSizes(window, libraryMenu, shelves, grid, bar);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(QMetaObject::invokeMethod(libraryMenu, "close"));
        QTRY_VERIFY(!libraryMenu->property("visible").toBool());
        for (const auto &collection : {"Essays", "Fiction", "Books"}) {
            QList<QUrl> sources;
            const QStringList titles = QString(collection) == "Essays"
                ? QStringList{"A Winter Morning", "On Light", "Blue Skies",
                              "The River", "After Rain", "Far Shores"}
                : QString(collection) == "Fiction"
                ? QStringList{"Blue Moon", "Old Roads", "Срібний Шлях", "Opal"}
                : QStringList{"Atlas","Islands","Maps","Poems","Sketches","Birds","Wood","Travel","Sky"};
            for (const auto &name : titles) {
                QFile source(temp.filePath(name + ".pdf"));
                QVERIFY(source.open(QIODevice::WriteOnly));
                QVERIFY(source.write("%PDF-1.7") > 0);
                sources.append(QUrl::fromLocalFile(source.fileName()));
            }
            shelf.add(sources, collection);
            QTRY_VERIFY_WITH_TIMEOUT(!shelf.busy(), 10000);
            QCOMPARE(shelf.selectedSection(), collection);
            QCOMPARE(shelf.entries().first().toMap()["title"],titles.first());
        }
        QImage art(220, 332, QImage::Format_RGB32);
        art.fill(QColor("#10313d"));
        QPainter painter(&art);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#ffb753"));
        painter.drawEllipse(40, 55, 140, 140);
        painter.setPen(Qt::white);
        painter.setFont(QFont("serif", 23, QFont::Bold));
        painter.drawText(art.rect().adjusted(0, 210, 0, 0), Qt::AlignCenter, "СОНЦЕ");
        painter.end();
        QBuffer png;
        QVERIFY(png.open(QIODevice::WriteOnly));
        QVERIFY(art.save(&png, "PNG"));
        const auto epub = temp.filePath("sample.epub");
        writeBook(epub, png.data());
        shelf.add({QUrl::fromLocalFile(epub)}, "Books");
        QTRY_VERIFY_WITH_TIMEOUT(!shelf.busy(), 10000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(shelf.collections(), QStringList({"Books", "Essays", "Fiction"}));
        QCOMPARE(shelf.entries().size(), 10);
        shelf.filter("Fiction", "ШЛЯХ");
        QCOMPARE(shelf.entries().size(), 1);
        QVERIFY(shelf.entries().first().toMap()["isNew"].toBool());
        shelf.filter("Fiction", "Сонце");
        QCOMPARE(shelf.entries().size(), 1);
        QVERIFY(!shelf.entries().first().toMap()["isNew"].toBool());
        QVERIFY(!shelf.entries().first().toMap().contains("started"));
        shelf.filter("Books", "blue");
        QCOMPARE(shelf.entries().size(), 2);
        shelf.filter("Books", "");
        QTRY_VERIFY(window->property("opened").toBool());
        // Exercise the popup itself. A populated C++ list alone cannot prove
        // that Qt Quick actually presents the collections.
        auto *button = window->findChild<QQuickItem *>("collectionsButton");
        auto *menu = window->findChild<QObject *>("collectionsMenu");
        QVERIFY(button && menu);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          button->mapToScene(button->boundingRect().center()).toPoint());
        QTRY_VERIFY(menu->property("opened").toBool());
        QCOMPARE(menu->property("count").toInt(), 3);
        QTRY_VERIFY_WITH_TIMEOUT(hasCover(window->contentItem()), 5000);
        QVERIFY(window->grabWindow().save("collections.png"));
        // Wayland can expose a test window without granting keyboard focus.
        if (menu->property("activeFocus").toBool())
            QTest::keyClick(window, Qt::Key_Escape);
        else
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(35, 310));
        QTRY_VERIFY(!menu->property("visible").toBool());
        const QImage frame = window->grabWindow();
        QVERIFY(!frame.isNull());
        QVERIFY(frame.save("shelf.png"));
        QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Vulkan);
        // Book size changes openings, never the depth of the wood.
        QVERIFY(resizeWindow(window, {768 + 12, 647}));
        QTRY_COMPARE(grid->property("cellWidth").toReal(), 192); // four 111-point slots plus gutters
        // A compositor may still expose the previous swapchain on resize.
        const auto portrait = window->contentItem()->grabToImage();
        QVERIFY(portrait);
        QTRY_VERIFY(!portrait->image().isNull());
        const auto image = portrait->image();
        QVERIFY(image.save("portrait.png"));
        // The face continues past the toolbar at both ends. A horizontal
        // divider here would make the toolbar look like a separate panel.
        const auto scale = image.width() / qreal(window->width());
        const int seam = qRound(bar->height() * scale);
        for (int x : {qRound(3 * scale), image.width() - qRound(3 * scale)}) {
            const auto above = image.pixelColor(x, seam - 1);
            const auto below = image.pixelColor(x, seam);
            QCOMPARE(image.pixelColor(x, image.height() / 2).alpha(), 255);
            QVERIFY(qAbs(qGray(above.rgb()) - qGray(below.rgb())) < 12);
        }
        // Corner shadows end at the rail's top. The front grain must run
        // across the full width without a vertical joint under either wall.
        const int side = qRound(rail->x() * scale);
        const int middle = image.height() - qRound(rail->height() * scale / 2);
        for (int x : {side, image.width() - side}) {
            const auto left = image.pixelColor(x - 1, middle);
            const auto right = image.pixelColor(x, middle);
            QVERIFY(qAbs(qGray(left.rgb()) - qGray(right.rgb())) < 16);
        }
        focusForInput(window);
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1.05);
        QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1.);
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
        QTRY_COMPARE(shelves->property("zoom").toReal(), .95);
        QVERIFY(QMetaObject::invokeMethod(window, "zoomBy", Q_ARG(double, -7.5)));
        QTRY_COMPARE(shelves->property("zoom").toReal(), 0.875);
        QCOMPARE(grid->property("cellHeight").toReal(), 173);
        QCOMPARE(grid->mapToScene({0, 192}).y() - grid->mapToScene({0, 0}).y(), 192);
        QCOMPARE(grid->property("cellWidth").toReal(), 153); // five slots with a remainder
        QCOMPARE(grid->property("contentHeight").toReal(), 2 * 173);
        QCOMPARE(rail->mapToScene({0, 0}), QPointF(6, window->height() - 6));
        QCOMPARE(bar->height(), 44);
        QVERIFY(window->grabWindow().save("compact.png"));
        auto *grain = window->findChild<QQuickItem *>("shelfGrain");
        QVERIFY(grain);
        const auto normalMap = grain->property("source").toUrl();
        QCOMPARE(normalMap, QUrl("qrc:/resources/wood/apple-panel.png"));
        // At 150% the ten books fill four rows in just over two visible bays.
        QVERIFY(QMetaObject::invokeMethod(window, "zoomBy", Q_ARG(double, 62.5)));
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1.5);
        QCOMPARE(grain->property("source").toUrl(), normalMap);
        QCOMPARE(grid->property("cellHeight").toReal(), 267);
        QCOMPARE(grid->parentItem()->property("bookWidth").toInt(), 167);
        QCOMPARE(grid->parentItem()->property("bookHeight").toInt(), 225);
        QCOMPARE(grid->parentItem()->property("treadDepth").toInt(), 12);
        QCOMPARE(grid->parentItem()->scale(), 1.);
        auto *surface = window->findChild<QQuickItem *>("shelfSurface");
        QVERIFY(surface);
        QCOMPARE(surface->property("pitch").toReal(), grid->property("cellHeight").toReal());
        QTRY_COMPARE(grid->property("contentHeight").toReal(), 4 * 267);
        QTRY_COMPARE(grid->height(), 597);
        QCOMPARE(rail->mapToScene({0, 0}), QPointF(6, window->height() - 6));
        QVERIFY(window->grabWindow().save("enlarged.png"));
        checkBookScroll(window, grid);
        if (QTest::currentTestFailed())
            return;
        // Reordering lower down must keep the same viewport after reload.
        const auto source = grid->mapToScene({90,90}).toPoint();
        const auto next = grid->mapToScene({380,90}).toPoint();
        const auto original = shelf.entries()[3].toMap()["workId"];
        const auto fiction = shelf.entriesFor("Fiction");
        wheel(window,source,{0,-360});
        QTRY_COMPARE(offset(grid),288);
        QTRY_VERIFY(!grid->property("moving").toBool());
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,source);
        QTRY_COMPARE_WITH_TIMEOUT(grid->property("grabbed").toInt(),3,1800);
        QTest::mouseMove(window,next,30);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,next);
        QTRY_COMPARE(shelf.entries()[4].toMap()["workId"],original);
        QCOMPARE(shelf.entriesFor("Fiction"),fiction);
        QTRY_COMPARE(offset(grid),288);
        grid->setProperty("contentY",0);
        QVERIFY(QMetaObject::invokeMethod(window, "zoomBy", Q_ARG(double, -50.)));
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1);
        QCOMPARE(grain->property("source").toUrl(), normalMap);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          button->mapToScene(button->boundingRect().center()).toPoint());
        QTRY_VERIFY(menu->property("opened").toBool());
        if (menu->property("activeFocus").toBool()) {
            menu->setProperty("currentIndex", 2);
            QTest::keyClick(window, Qt::Key_Return);
        } else {
            QQuickItem *choice = nullptr;
            QVERIFY(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, choice),
                                              Q_ARG(int, 2)));
            QVERIFY(choice);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              choice->mapToScene(choice->boundingRect().center()).toPoint());
        }
        QTRY_COMPARE(window->property("currentSection").toString(), QString("Fiction"));
        QCOMPARE(shelf.entries().size(), 4);
        checkNavigation(window, shelf, grid, shelves, menu);
        if (QTest::currentTestFailed())
            return;
        checkEditing(window, shelf, menu);
        if (QTest::currentTestFailed())
            return;
        auto *maximize = window->findChild<QQuickItem *>("maximizeButton");
        QVERIFY(maximize);
        const auto toggle = [&] {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              maximize->mapToScene(maximize->boundingRect().center()).toPoint());
        };
        const auto restored = window->size();
        toggle();
        QTRY_COMPARE(window->visibility(), QWindow::Maximized);
        QTRY_VERIFY(!trim->isVisible());
        QVERIFY(!rail->isVisible());
        QCOMPARE(shelves->width(), window->width());
        // The requested state changes before KWin supplies the new geometry.
        QTRY_VERIFY(window->size() != restored);
        checkPadding();
        toggle();
        QTRY_COMPARE(window->visibility(), QWindow::Windowed);
        QTRY_COMPARE(window->size(), restored);
        checkPadding();
        QVERIFY(QMetaObject::invokeMethod(window, "toggleFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QTRY_VERIFY(!trim->isVisible());
        QVERIFY(!rail->isVisible());
        QTRY_VERIFY(window->size() != restored);
        checkPadding();
        // Capture the scene independently of the changing Wayland swapchain.
        const auto full = window->contentItem()->grabToImage();
        QVERIFY(full);
        QTRY_VERIFY(!full->image().isNull());
        QVERIFY(full->image().save("fullscreen.png"));
        QCOMPARE(bar->x(), 0);
        QCOMPARE(bar->y(), 0);
        QCOMPARE(shelves->width(), window->width());
        QVERIFY(QMetaObject::invokeMethod(window, "toggleFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::Windowed);
        QTRY_COMPARE(window->size(), restored);
        QTRY_VERIFY(trim->isVisible());
        QVERIFY(rail->isVisible());
        checkPadding();
        QTest::mouseMove(window, QPoint(window->width() - 9, 22));
        QVERIFY(window->cursor().shape() != Qt::SizeHorCursor);
        // The terminal waits for app.exec() to return. A hidden window alone
        // is insufficient, especially when automatic quit is inhibited.
        QEventLoopLocker lock;
        QTimer timeout;
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, [] { QCoreApplication::exit(2); });
        timeout.start(3000);
        QTimer::singleShot(0, window, [window] {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              QPoint(window->width() - 9, 22));
        });
        QCOMPARE(QCoreApplication::exec(), 0);
        QVERIFY(!window->isVisible());
        QVERIFY(warnings.isEmpty());
    }
private:
    static QQuickItem *visibleControl(QQuickItem *item, const QString &name)
    {
        if (!item->isVisible()) return nullptr;
        if (item->objectName() == name) return item;
        for (auto *child : item->childItems())
            if (auto *match = visibleControl(child, name)) return match;
        return nullptr;
    }

    static void checkSizes(QQuickWindow *window, QObject *menu, QQuickItem *shelves,
                           QQuickItem *grid, QQuickItem *bar)
    {
        auto press = [window,menu](const QString &name, Qt::MouseButton mouse = Qt::LeftButton) {
            auto *button = visibleControl(window->contentItem(), name);
            QVERIFY2(button, qPrintable(name));
            QTest::mouseClick(window, mouse, Qt::NoModifier,
                button->mapToScene(button->boundingRect().center()).toPoint());
            QTRY_VERIFY(menu->property("opened").toBool());
        };
        press("interfaceSizeIncrease");
        QTRY_COMPARE(window->property("interfaceScale").toReal(), 1.05);
        // The scene transform uses a float matrix for fractional scales.
        QVERIFY(qAbs(bar->mapToScene({0,44}).y() - 46.2) < 0.0001);
        QCOMPARE(shelves->property("zoom").toReal(), 1.);
        press("interfaceSizeIncrease", Qt::RightButton);
        QTRY_COMPARE(window->property("interfaceScale").toReal(), 1.075);
        press("bookSizeIncrease", Qt::RightButton);
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1.025);
        press("bookSizeDecrease");
        QTRY_COMPARE(shelves->property("zoom").toReal(), .975);
        QCOMPARE(grid->property("cellHeight").toReal(), 188.);
        QTRY_COMPARE(QSettings().value("shelf/interfacePercent").toReal(), 107.5);
        QTRY_COMPARE(QSettings().value("shelf/bookPercent").toReal(), 97.5);
        auto *label = visibleControl(window->contentItem(), "interfaceSizeReset");
        QVERIFY(label);
        QCOMPARE(label->property("text").toString(), "107.5%");
        QVERIFY(window->grabWindow().save("sizes.png"));
        press("interfaceSizeDecrease", Qt::RightButton);
        QTRY_COMPARE(window->property("interfaceScale").toReal(), 1.05);
        press("interfaceSizeReset");
        QTRY_COMPARE(window->property("interfaceScale").toReal(), 1.);
        QCOMPARE(grid->property("cellHeight").toReal(), 188.);
        press("interfaceSizeDecrease");
        QTRY_COMPARE(window->property("interfaceScale").toReal(), .95);
        press("bookSizeDecrease", Qt::RightButton);
        QTRY_COMPARE(shelves->property("zoom").toReal(), .95);
        // A regular click from a half-step near a limit stops at that limit.
        QVERIFY(QMetaObject::invokeMethod(window, "zoomBy", Q_ARG(double, 52.5)));
        press("bookSizeIncrease");
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1.5);
        QVERIFY(QMetaObject::invokeMethod(window, "interfaceBy", Q_ARG(double, -17.5)));
        press("interfaceSizeDecrease");
        QTRY_COMPARE(window->property("interfaceScale").toReal(), .75);
        press("bookSizeReset");
        QTRY_COMPARE(shelves->property("zoom").toReal(), 1.);
        press("interfaceSizeReset");
        QTRY_COMPARE(window->property("interfaceScale").toReal(), 1.);
        QCOMPARE(bar->mapToScene({0,44}).y(),44.);
    }

    static bool resizeWindow(QQuickWindow *window, QSize size)
    {
        // On Wayland the local size changes immediately. An outstanding
        // configure can still restore the old dimensions on the next frame.
        QSignalSpy frames(window, &QQuickWindow::frameSwapped);
        int stable = 0;
        for (int i = 0; i < 12; ++i) {
            if (window->size() != size) {
                window->resize(size);
                stable = 0;
            }
            window->update();
            if (!frames.wait(500)) {
                stable = 0;
                continue;
            }
            if (window->size() == size && ++stable == 2)
                return true;
        }
        return false;
    }

    static void focusForInput(QQuickWindow *window)
    {
        // KWin may expose the test window in the background. Supply focus to
        // Qt's test process locally, without requesting desktop activation.
        if (QGuiApplication::focusWindow() != window)
            QWindowSystemInterface::handleFocusWindowChanged<QWindowSystemInterface::SynchronousDelivery>(window);
        QCOMPARE(QGuiApplication::focusWindow(),window);
    }

    static void checkEditing(QQuickWindow *window, Shelf &shelf, QObject *menu)
    {
        auto *actions = window->findChild<QObject *>("bookActions");
        auto *context = window->findChild<QObject *>("bookMenu");
        auto *editor = window->findChild<QObject *>("bookEditor");
        auto *title = window->findChild<QQuickItem *>("bookTitle");
        auto *name = window->findChild<QQuickItem *>("collectionName");
        auto *bar = window->findChild<QQuickItem *>("collectionsButton");
        auto *button = window->findChild<QQuickItem *>("editCollection");
        auto *find = window->findChild<QQuickItem *>("findButton");
        auto *search = window->findChild<QQuickItem *>("searchField");
        QVERIFY(actions && context && editor && title && name && bar && button && find && search);
        auto click = [=](QQuickItem *item) {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              item->mapToScene(item->boundingRect().center()).toPoint());
        };
        auto *settings = window->findChild<QQuickItem *>("libraryButton");
        auto *options = window->findChild<QObject *>("libraryMenu");
        QVERIFY(settings && options);
        const auto checkTab = [window] {
            const auto *focused = window->activeFocusItem();
            QTest::keyClick(window, Qt::Key_Tab);
            QCOMPARE(window->activeFocusItem(), focused);
            QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
            QCOMPARE(window->activeFocusItem(), focused);
        };
        focusForInput(window);
        checkTab();
        auto *hint = window->findChild<QQuickItem *>("shelfHint");
        QVERIFY(hint && !hint->isEnabled());
        // Exercise both orders of the delayed hint and the opening click.
        for (bool waitForHint : {false, true}) {
            focusForInput(window);
            QTRY_VERIFY(hint->property("allowed").toBool());
            QTest::mouseMove(window, QPoint(420, 38));
            QTRY_VERIFY(!bar->property("hovered").toBool());
            QTest::mouseMove(window, bar->mapToScene(bar->boundingRect().center()).toPoint());
            if (waitForHint) {
                // A real pointer or KWin can take focus away during the
                // hover delay. Only re-enter after an external interruption.
                QTRY_VERIFY([&] {
                    if (!window->isActive() || !bar->property("hovered").toBool()) {
                        focusForInput(window);
                        QTest::mouseMove(window, QPoint(420, 38));
                        QTest::mouseMove(window, bar->mapToScene(bar->boundingRect().center()).toPoint());
                    }
                    return hint->isVisible();
                }());
                QVERIFY(window->grabWindow().save("hint.png"));
            }
            click(bar);
            QTRY_VERIFY(menu->property("opened").toBool());
            QTest::qWait(730);
            checkTab();
            QVERIFY(!hint->isVisible());
            click(bar);
            QTRY_VERIFY(!menu->property("visible").toBool());
        }
        for (int i = 0; i < 3; ++i) {
            click(bar);
            QTRY_VERIFY(menu->property("opened").toBool());
            click(bar);
            QTRY_VERIFY(!menu->property("visible").toBool());
        }
        click(bar);
        click(settings);
        QTRY_VERIFY(options->property("opened").toBool());
        QVERIFY(!menu->property("visible").toBool());
        QVERIFY(window->grabWindow().save("settings.png"));
        click(bar);
        QTRY_VERIFY(menu->property("opened").toBool());
        QVERIFY(!options->property("visible").toBool());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,QPoint(510,310));
        QTRY_VERIFY(!menu->property("visible").toBool());
        click(settings);
        click(settings);
        QTRY_VERIFY(!options->property("visible").toBool());
        QTest::keyClick(window,Qt::Key_L,Qt::ControlModifier);
        QTRY_VERIFY(menu->property("opened").toBool());
        QTest::keyClick(window,Qt::Key_L,Qt::ControlModifier);
        QTRY_VERIFY(!menu->property("visible").toBool());
        auto *searchBox = window->findChild<QQuickItem *>("searchBox");
        auto *lens = window->findChild<QQuickItem *>("searchLens");
        auto *clear = window->findChild<QQuickItem *>("clearSearch");
        QVERIFY(searchBox && lens && clear);
        QVERIFY(find->isVisible() && !search->isVisible());
        const auto dock = searchBox->position();
        const auto buttonPoint = find->mapToScene(find->boundingRect().center()).toPoint();
        QCOMPARE(searchBox->width(), 30);
        QVERIFY(!searchBox->property("recessed").toBool());
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, buttonPoint);
        QVERIFY(searchBox->property("recessed").toBool());
        QCOMPARE(searchBox->position(), dock);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, buttonPoint);
        QTRY_VERIFY(search->hasActiveFocus());
        QTRY_COMPARE(searchBox->property("expansion").toReal(), 1.);
        QVERIFY(search->width() > 160);
        QVERIFY(qAbs(searchBox->x() + searchBox->width()/2 - window->width()/2.) <= 0.5);
        checkTab();
        QVERIFY(search->hasActiveFocus());
        QVERIFY(window->grabWindow().save("search-open.png"));

        // While returning to its dock, one full-opacity well owns the lens.
        // Reverse in flight with Ctrl+F and keep the same position.
        click(clear);
        QTRY_VERIFY(searchBox->property("expansion").toReal() < 0.9);
        const auto partial = searchBox->position();
        QVERIFY(partial.x() < dock.x());
        QVERIFY(searchBox->property("recessed").toBool());
        QVERIFY(lens->isVisible() && lens->parentItem() == searchBox);
        QCOMPARE(searchBox->opacity(), 1.);
        QCOMPARE(lens->opacity(), 1.);
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        // QtTest dispatches modifier presses separately, during which a
        // frame may pass. A reversal must stay between the two endpoints.
        QVERIFY(searchBox->x() > searchBox->property("fullX").toReal());
        QVERIFY(searchBox->x() < dock.x());
        QTRY_VERIFY(search->hasActiveFocus());
        QTRY_COMPARE(searchBox->property("expansion").toReal(), 1.);
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!search->isVisible());
        QCOMPARE(searchBox->position(), dock);
        QCOMPARE(searchBox->width(), 30);
        QVERIFY(!searchBox->property("recessed").toBool());
        QTest::keyClick(window,Qt::Key_N,Qt::ControlModifier);
        QTRY_VERIFY(name->hasActiveFocus());
        name->setProperty("text","Reading");
        QTest::keyClick(window,Qt::Key_Return);
        QTRY_COMPARE(shelf.selectedSection(),"Reading");
        QCOMPARE(shelf.entries().size(),0);
        QVERIFY(!window->findChild<QQuickItem *>("libraryWelcome")->isVisible());
        QTest::qWait(120);
        QVERIFY(window->grabWindow().save("empty-collection.png"));
        click(bar);
        QTRY_VERIFY(menu->property("opened").toBool());
        click(button);
        QTRY_VERIFY(menu->property("renaming").toBool());
        QQuickItem *choice = nullptr;
        QVERIFY(QMetaObject::invokeMethod(menu,"itemAt",Q_RETURN_ARG(QQuickItem *,choice),Q_ARG(int,3)));
        QVERIFY(choice);
        click(choice);
        QTRY_VERIFY(name->hasActiveFocus());
        name->setProperty("text","To read");
        QTest::keyClick(window,Qt::Key_Return);
        QTRY_COMPARE(shelf.selectedSection(),"To read");
        QTRY_VERIFY(!menu->property("visible").toBool());

        shelf.filter("Collected Essays","");
        QTRY_COMPARE(shelf.entries().size(),6);
        auto *grid = window->findChild<QQuickItem *>("shelfGrid");
        const auto pos = [&](int i) {
            return grid->mapToScene({(i + 0.5)*grid->property("cellWidth").toReal(),95}).toPoint();
        };
        // Hovering a cover should leave its pixels alone, including its edges.
        QTest::mouseMove(window, QPoint(410, 38));
        QTest::qWait(120);
        const auto beforeHover = window->grabWindow();
        const auto ratio = beforeHover.devicePixelRatio();
        const auto box = QRectF((pos(0) - QPoint(80, 80)) * ratio, QSizeF(160, 160) * ratio).toRect();
        QTest::mouseMove(window, pos(0));
        QTest::qWait(100);
        QCOMPARE(window->grabWindow().copy(box), beforeHover.copy(box));
        QTRY_VERIFY(hint->isVisible());
        QVERIFY(window->grabWindow().save("book-hint.png"));
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,pos(0));
        QTRY_VERIFY(context->property("opened").toBool());
        QVERIFY(!hint->isVisible());
        const auto *pager = window->findChild<QQuickItem *>("bookshelf");
        QVERIFY(pager && !pager->property("hintsEnabled").toBool());
        QVERIFY(window->grabWindow().save("context.png"));
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!context->property("visible").toBool());
        QVERIFY(pager->property("hintsEnabled").toBool());
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,pos(0));
        QTRY_VERIFY(context->property("opened").toBool());
        context->setProperty("currentIndex",1);
        QTest::keyClick(window,Qt::Key_Return);
        QTRY_VERIFY(editor->property("opened").toBool());
        checkTab();
        QVERIFY(title->hasActiveFocus());
        QVERIFY(window->grabWindow().save("details.png"));
        QTemporaryDir picks;
        QImage jacket(240, 350, QImage::Format_RGB32);
        jacket.fill(QColor("#153957"));
        const auto path = picks.filePath("jacket.png");
        QVERIFY(jacket.save(path));
        shelf.lookup()->local(QUrl::fromLocalFile(path));
        QTRY_VERIFY(!shelf.lookup()->busy());
        QVERIFY(!shelf.lookup()->selected().key().isEmpty());
        QVERIFY(QFile::remove(path));
        auto *findOnline = window->findChild<QQuickItem *>("findBook");
        auto *finder = window->findChild<QObject *>("bookSearch");
        QVERIFY(findOnline && finder);
        click(findOnline);
        QTRY_VERIFY(finder->property("opened").toBool());
        auto *provider = window->findChild<QQuickItem *>("bookProvider");
        auto *query = window->findChild<QQuickItem *>("bookQuery");
        QVERIFY(provider && query);
        // ComboBox defers creation of the popup until it is requested.
        auto *providers = provider->property("popup").value<QObject *>();
        QVERIFY(providers);
        const auto term = query->property("text");
        const auto originalPalette = QGuiApplication::palette();
        const auto restorePalette = qScopeGuard([&] { QGuiApplication::setPalette(originalPalette); });
        for (bool dark : {false, true}) {
            QPalette palette = originalPalette;
            palette.setColor(QPalette::Window, dark ? Qt::black : Qt::white);
            palette.setColor(QPalette::ButtonText, dark ? Qt::white : Qt::black);
            palette.setColor(QPalette::Text, dark ? Qt::white : Qt::black);
            palette.setColor(QPalette::Dark, dark ? Qt::white : Qt::black);
            QGuiApplication::setPalette(palette);
            click(provider);
            QTRY_VERIFY(providers->property("opened").toBool());
            auto *label = provider->property("contentItem").value<QQuickItem *>();
            auto *choices = providers->property("contentItem").value<QQuickItem *>();
            QVERIFY(label && choices);
            QCOMPARE(label->property("color").value<QColor>(), QColor("#542f14"));
            QTRY_COMPARE(choices->property("count").toInt(), 2);
            QTRY_VERIFY(choices->height() > 0);
            QTest::qWait(60);
            QVERIFY(window->grabWindow().save(dark ? "provider-dark.png" : "provider-light.png"));
            const QPointF row(choices->width() / 2, choices->height() * (dark ? 0.25 : 0.75));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, choices->mapToScene(row).toPoint());
            QTRY_VERIFY(!providers->property("visible").toBool());
            QCOMPARE(provider->property("currentText").toString(), dark ? "Open Library" : "Crossref");
            QCOMPARE(query->property("text"), term);
        }
        click(provider);
        QTRY_VERIFY(providers->property("opened").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!providers->property("visible").toBool());
        QVERIFY(finder->property("opened").toBool());
        click(provider);
        QTRY_VERIFY(providers->property("opened").toBool());
        click(query);
        QTRY_VERIFY(!providers->property("visible").toBool());
        QVERIFY(finder->property("opened").toBool());
        click(provider);
        QTRY_VERIFY(providers->property("opened").toBool());
        click(provider);
        QTRY_VERIFY(!providers->property("visible").toBool());
        QVERIFY(finder->property("opened").toBool());
        QVERIFY(!finder->property("searched").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!finder->property("visible").toBool());
        QVERIFY(editor->property("opened").toBool());
        QVERIFY(window->grabWindow().save("details-custom.png"));
        auto *save = window->findChild<QQuickItem *>("saveDetails");
        QVERIFY(save);
        title->setProperty("text","  ");
        QVERIFY(!save->isEnabled());
        title->setProperty("text","A new title");
        QVERIFY(save->isEnabled());
        click(save);
        QTRY_VERIFY(!shelf.busy());
        QCOMPARE(shelf.entries().first().toMap()["title"],"A new title");
        QVERIFY(shelf.entries().first().toMap()["customCover"].toBool());

        // iBooks allows a half-second hold even outside Edit. A short
        // horizontal gesture still turns the page (tested in checkNavigation).
        const auto work = shelf.entries().first().toMap()["workId"];
        auto hold = [&](int from, int to) {
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,pos(from));
            QTRY_COMPARE_WITH_TIMEOUT(grid->property("grabbed").toInt(),from,1800);
            QTest::mouseMove(window,pos(to),30);
        };
        shelf.filter("Collected Essays","blue");
        QTRY_COMPARE(shelf.entries().size(),2);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,pos(0));
        QTest::qWait(580);
        QCOMPARE(grid->property("grabbed").toInt(),-1);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos(0));
        shelf.filter("Collected Essays","");
        QTRY_COMPARE(shelf.entries().size(),6);
        QTRY_COMPARE(grid->property("count").toInt(),6);
        // Checking the final order alone misses a brief shift of every
        // preceding book through slot -1 while the grabbed index changes.
        auto *content = grid->property("contentItem").value<QQuickItem *>();
        QVERIFY(content);
        const auto tile = [content](int index) -> QQuickItem * {
            for (auto *item : content->childItems())
                if (item->property("modelData").isValid() && item->property("index") == index)
                    return item;
            return nullptr;
        };
        QTRY_VERIFY(tile(0) && tile(1) && tile(2));
        QSignalSpy firstSlot(tile(0), SIGNAL(slotChanged()));
        QSignalSpy secondSlot(tile(1), SIGNAL(slotChanged()));
        QVERIFY(firstSlot.isValid() && secondSlot.isValid());
        auto *hit = tile(2)->findChild<QQuickItem *>("bookHit");
        QVERIFY(hit);
        const auto edge = hit->mapToScene({5, hit->height() / 2}).toPoint();
        const auto unchanged = shelf.version();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,edge);
        QTRY_COMPARE_WITH_TIMEOUT(grid->property("grabbed").toInt(),2,1800);
        QTest::qWait(160);
        QCOMPARE(grid->property("destination").toInt(),2);
        QVERIFY(firstSlot.isEmpty() && secondSlot.isEmpty());
        const auto near = edge - QPoint(65,0);
        QTest::mouseMove(window,near,30);
        QCOMPARE(grid->property("destination").toInt(),2);
        QVERIFY(firstSlot.isEmpty() && secondSlot.isEmpty());
        QTest::mouseMove(window,pos(0),30);
        QTRY_COMPARE(grid->property("destination").toInt(),0);
        QTest::keyClick(window,Qt::Key_Escape);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos(0));
        QCOMPARE(grid->property("grabbed").toInt(),-1);
        QCOMPARE(shelf.version(),unchanged);
        QCOMPARE(shelf.entries().first().toMap()["workId"],work);
        hold(0,2);
        QCOMPARE(grid->property("grabbed").toInt(),0);
        QTRY_COMPARE(grid->property("destination").toInt(),2);
        QTest::qWait(150);
        QVERIFY(window->grabWindow().save("reorder.png"));
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos(2));
        QTRY_COMPARE(shelf.entries()[2].toMap()["workId"],work);
        QCOMPARE(shelf.selectedSection(),"Collected Essays");
        QCOMPARE(shelf.entriesFor("Collected Essays"), shelf.entries());
        auto count = [=] { return actions->property("count").toInt(); };
        QTest::keyClick(window,Qt::Key_E,Qt::ControlModifier);
        QTRY_VERIFY(actions->property("selecting").toBool());
        hold(2,0);
        QCOMPARE(grid->property("grabbed").toInt(),2);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos(0));
        QTRY_COMPARE(shelf.entries()[0].toMap()["workId"],work);
        QCOMPARE(count(),0);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,pos(0));
        QTRY_COMPARE(count(),1);
        QTest::qWait(60);
        QVERIFY(window->grabWindow().save("book-markers.png"));
        QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,pos(2));
        QCOMPARE(count(),3);
        QTest::mouseClick(window,Qt::LeftButton,Qt::ControlModifier,pos(1));
        QCOMPARE(count(),2);
        const auto home = shelf.entriesFor("Books");
        QTest::keyClick(window,Qt::Key_M,Qt::ControlModifier);
        QTRY_VERIFY(menu->property("opened").toBool());
        QCOMPARE(menu->property("checkedName").toString(),"Collected Essays");
        QCOMPARE(menu->property("count").toInt(),4);
        menu->setProperty("currentIndex",1);
        QTest::keyClick(window,Qt::Key_Return);
        QVERIFY(menu->property("opened").toBool());
        QVERIFY(window->grabWindow().save("move.png"));
        menu->setProperty("currentIndex",3);
        QTest::keyClick(window,Qt::Key_Return);
        QTRY_COMPARE(shelf.entriesFor("To read").size(),2);
        QTRY_COMPARE(shelf.selectedSection(),"To read");
        QCOMPARE(shelf.entries().size(),2);
        QCOMPARE(shelf.entries()[0].toMap()["workId"],work);
        QCOMPARE(shelf.entriesFor("Books"), home);
        shelf.filter("Collected Essays","");
        QCOMPARE(shelf.entries().size(),4);
        QCOMPARE(count(),0);
        QVERIFY(!actions->property("selecting").toBool());
        QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
        QTRY_COMPARE(count(),4);
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_COMPARE(count(),0);
        // A short window should scroll just the rows. Check inline creation
        // from the top of a list that extends beyond the bottom edge.
        const auto size = window->size();
        QVERIFY(resizeWindow(window, {660,400}));
        Curation client(shelf.root(),false);
        for (int i=0; i<7; ++i) {
            const auto data = client.call("manage_collections",{});
            QJsonObject args{{"library_id",data["library_id"]},{"expected_revision",data["generation"]},
                             {"patch",QJsonObject{{"name",QString("Series %1").arg(i)}}}};
            args["preview_token"] = client.call("manage_collections",args)["preview_token"];
            args["request_id"] = QString("append-%1").arg(i);
            client.call("manage_collections",args);
        }
        QTRY_COMPARE(shelf.collections().size(),11);
        click(bar);
        QTRY_VERIFY(menu->property("opened").toBool());
        auto *list = window->findChild<QQuickItem *>("collectionList");
        auto *add = window->findChild<QQuickItem *>("newCollection");
        QVERIFY(list && add);
        const auto footer = add->mapToScene({0,0});
        QVERIFY(footer.y()+add->height() < window->height());
        QVERIFY(list->height() < list->property("contentHeight").toReal());
        wheel(window,list->mapToScene({75,80}),{0,-240});
        QTRY_VERIFY(offset(list)>0);
        QCOMPARE(footer,add->mapToScene({0,0}));
        click(add);
        QTRY_VERIFY(name->hasActiveFocus());
        QTRY_VERIFY(name->mapToItem(list,{0,name->height()}).y() <= list->height());
        QVERIFY(name->mapToItem(list,{0,0}).y() >= 0);
        QVERIFY(window->grabWindow().save("new.png"));
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!name->isVisible());
        QVERIFY(QMetaObject::invokeMethod(menu,"close"));
        QVERIFY(resizeWindow(window, size));
        // An order change in Edit should preserve the active collection.
        click(bar);
        QTRY_VERIFY(menu->property("opened").toBool());
        click(button);
        QTRY_VERIFY(menu->property("renaming").toBool());
        QQuickItem *row = nullptr;
        QVERIFY(QMetaObject::invokeMethod(menu,"itemAt",Q_RETURN_ARG(QQuickItem *,row),Q_ARG(int,1)));
        QVERIFY(row);
        const auto grip = row->mapToScene({row->width()-25,row->height()/2}).toPoint();
        QVERIFY(window->grabWindow().save("edit-collections.png"));
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,grip);
        QTRY_COMPARE(menu->property("grabbed").toInt(),1);
        QTest::mouseMove(window,grip+QPoint(0,90),25);
        QTRY_COMPARE(menu->property("dropIndex").toInt(),3);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,grip+QPoint(0,90));
        QTRY_COMPARE(shelf.collections().at(3),"Collected Essays");
        QTest::keyClick(window,Qt::Key_Up,Qt::AltModifier);
        QTRY_COMPARE(shelf.collections().at(2),"Collected Essays");
        QCOMPARE(shelf.selectedSection(),"Collected Essays");
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        QTest::mouseClick(window,Qt::LeftButton,Qt::ControlModifier,pos(0));
        QTRY_COMPARE(count(),1);
        QTest::keyClick(window,Qt::Key_F2);
        QTRY_VERIFY(editor->property("opened").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!editor->property("visible").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_COMPARE(count(),0);
    }

    static qreal offset(QQuickItem *grid)
    {
        return grid->property("contentY").toReal() - grid->property("originY").toReal();
    }

    static void wheel(QQuickWindow *window, QPointF position, QPoint angle,
                      QPoint pixels = {}, Qt::ScrollPhase phase = Qt::NoScrollPhase)
    {
        // Qt 6.12 converts the logical position to native pixels internally.
        QTest::wheelEvent(window, position, angle, pixels, Qt::NoModifier, phase);
    }

    static void checkNavigation(QQuickWindow *window, Shelf &shelf, QQuickItem *grid,
                                QQuickItem *pager, QObject *menu)
    {
        QTRY_VERIFY(!menu->property("visible").toBool());
        const auto point = grid->mapToScene({120,90});
        auto section = [&] { return window->property("currentSection").toString(); };
        auto shift = [&](int angle) {
            QTest::wheelEvent(window, point, {0,angle}, {0,angle/8}, Qt::ShiftModifier);
        };
        focusForInput(window);
        QVERIFY(window->property("canNavigate").toBool());
        QTest::keyClick(window,Qt::Key_Down);
        QTRY_COMPARE(offset(grid),96.);
        QTest::keyClick(window,Qt::Key_Up);
        QTRY_COMPARE(offset(grid),0.);
        QTest::keyClick(window,Qt::Key_Right);
        QTRY_COMPARE(section(),QString("Books")); // last custom collection wraps to Books
        QTest::keyClick(window,Qt::Key_Left);
        QTRY_COMPARE(section(),"Fiction");
        QTest::keyClick(window,Qt::Key_Left);
        QTRY_COMPARE(section(),"Essays");
        QCOMPARE(shelf.entries().size(),6);
        QTest::keyClick(window,Qt::Key_Right);
        QTRY_COMPARE(section(),"Fiction");
        for (int i = 0; i < 7; ++i)
            shift(15);
        QCOMPARE(pager->property("direction").toInt(),0);
        shift(15);
        QTRY_COMPARE(section(),"Essays");
        QCOMPARE(offset(grid),0.);
        shift(-120);
        QTRY_COMPARE(section(),"Fiction");
        wheel(window,point,{120,0});
        QTRY_COMPARE(section(),"Essays");
        // A touchpad stream has distinct timestamps. Qt may compress updates
        // having the same timestamp when tests inject them in a tight loop.
        quint64 timestamp = 1000;
        const auto gesture = [&](QPoint pixels, Qt::ScrollPhase phase) {
            QWheelEvent event(point,window->mapToGlobal(point),pixels,pixels*8,
                              Qt::NoButton,Qt::NoModifier,phase,false);
            event.setTimestamp(timestamp += 10);
            QCoreApplication::sendEvent(window,&event);
        };
        gesture({},Qt::ScrollBegin);
        for (int i = 0; i < 8; ++i)
            gesture({24,2},Qt::ScrollUpdate);
        gesture({},Qt::ScrollEnd);
        QTRY_COMPARE(section(),QString("Books"));
        QCOMPARE(offset(grid),0.);
        wheel(window, point, {}, {0,-6});
        QCOMPARE(offset(grid),6.);
        shift(120);
        QTest::qWait(45);
        QCOMPARE(offset(grid),6.); // the outgoing snapshot keeps its offset
        QTRY_COMPARE(section(),"Fiction");
        QCOMPARE(offset(grid),0.);
        shift(-120);
        QTRY_COMPARE(section(),QString("Books"));

        const auto drag = [&](int travel, bool capture) {
            const QPoint start = grid->mapToScene({grid->width()/2,180}).toPoint();
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
            for (int i = 1; i <= 10; ++i)
                QTest::mouseMove(window,start+QPoint(travel*i/10,2),10);
            if (capture) {
                QTest::qWait(90);
                QVERIFY(qAbs(pager->property("displacement").toReal()) > 0.15);
                QVERIFY(window->grabWindow().save("swipe.png"));
            }
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,start+QPoint(travel,2));
        };
        drag(-30,false);
        QTest::qWait(260);
        QCOMPARE(section(),QString("Books"));
        drag(-260,true);
        QTRY_COMPARE(section(),"Essays");
        drag(260,false);
        QTRY_COMPARE(section(),QString("Books"));

        auto *field = window->findChild<QQuickItem *>("searchField");
        QVERIFY(field);
        QTest::keyClick(window,Qt::Key_F,Qt::ControlModifier);
        QTRY_VERIFY(field->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_B);
        QTest::keyClick(window,Qt::Key_L);
        QTest::keyClick(window,Qt::Key_Left);
        QCOMPARE(field->property("cursorPosition").toInt(),1);
        QTest::keyClick(window,Qt::Key_Right);
        QTest::qWait(250);
        QCOMPARE(section(),QString("Books"));
        QCOMPARE(shelf.entries().size(),2);
        QCOMPARE(shelf.entries()[0].toMap()["section"],"Essays");
        QCOMPARE(shelf.entries()[1].toMap()["section"],"Fiction");
        QTest::keyClick(window,Qt::Key_Return);
        QTest::keyClick(window,Qt::Key_Right);
        QCOMPARE(pager->property("direction").toInt(),0);
        field->forceActiveFocus();
        QTest::keyClick(window,Qt::Key_X);
        QTRY_VERIFY(shelf.entries().isEmpty());
        QTest::qWait(120);
        QVERIFY(window->grabWindow().save("empty-search.png"));
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_COMPARE(shelf.entries().size(),10);
        QTest::keyClick(window,Qt::Key_Right);
        QTRY_COMPARE(section(),"Essays");
        QTRY_COMPARE(shelf.entries().size(),6);

        // A separate catalog connection renames the active section. Both the
        // checked item in the picker and the title must follow its stable ID.
        Curation client(shelf.root(),false);
        const auto sections = client.call("manage_collections",{});
        const auto first = sections["items"].toArray().at(1).toObject();
        QJsonObject change{{"library_id",sections["library_id"]},{"expected_revision",first["revision"]},
                           {"section_id",first["section_id"]},{"patch",QJsonObject{{"name","Collected Essays"}}}};
        const auto preview = client.call("manage_collections",change);
        change["preview_token"] = preview["preview_token"];
        change["request_id"] = "rename";
        client.call("manage_collections",change);
        QTRY_COMPARE(section(),"Collected Essays");
        QCOMPARE(shelf.entries().size(),6);
        QVERIFY(QMetaObject::invokeMethod(menu,"open"));
        QTRY_VERIFY(menu->property("opened").toBool());
        QQuickItem *active = nullptr;
        QVERIFY(QMetaObject::invokeMethod(menu,"itemAt",Q_RETURN_ARG(QQuickItem *,active),Q_ARG(int,1)));
        QVERIFY(active && active->property("active").toBool());
        QCOMPARE(active->property("text").toString(),section());
        QVERIFY(QMetaObject::invokeMethod(menu,"close"));
        QTRY_VERIFY(!menu->property("visible").toBool());
    }

    static void checkEmptyScroll(QQuickWindow *window, QQuickItem *grid)
    {
        // Pull far enough to expose the old overlapping 287-point top
        // panel. Check while held, before any bounce could hide the bug.
        const QPoint start(100, 100);
        const int distance = qMin(530, window->height() - 140);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(window, start + QPoint(0, distance * i / 10), 12);
        const auto held = offset(grid);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(0, distance));
        QCOMPARE(held, 0);
        QTRY_VERIFY(!grid->property("moving").toBool());

        // Qt Wayland can supply both deltas for one physical wheel click.
        // Check the side wall as well as the middle of an empty bay.
        wheel(window, grid->mapToScene({3, 100}), {0, -120}, {0, -15});
        QTRY_COMPARE(offset(grid), 96.);
        wheel(window, start, {0, -1200});
        QTRY_COMPARE(offset(grid), 192);
        // Excess travel at the end must not consume the first reverse tick.
        wheel(window, start, {0, 15});
        QTRY_COMPARE(offset(grid), 180.);
        wheel(window, start, {0, 1200});
        QTRY_COMPARE(offset(grid), 0.);

        // The finest angle delta is smaller than one logical pixel. Keep
        // each fraction, even when a whole notch arrives in a single frame.
        for (int i = 1; i <= 120; ++i)
            wheel(window, start, {0, -1});
        QTRY_VERIFY(qFuzzyCompare(offset(grid), 96.));
        for (int i = 0; i < 8; ++i)
            wheel(window, start, {0, 15}, {0, 2});
        QTRY_VERIFY(qFuzzyIsNull(offset(grid)));

        // A single high-resolution tick should move over multiple frames.
        wheel(window, start, {0, -15}, {0, -2});
        QVERIFY(offset(grid) < 12);
        QTRY_VERIFY(offset(grid) > 0 && offset(grid) < 12);
        QTRY_COMPARE(offset(grid), 12.);
        wheel(window, start, {0, -120});
        QTRY_VERIFY(offset(grid) > 12 && offset(grid) < 108);
        // Send synchronously so the animation cannot take another step
        // between reading the current position and dispatching the event.
        const auto interrupt = [&](int angle, int pixels, Qt::ScrollPhase phase) {
            QWheelEvent event(start,window->mapToGlobal(start),{0,pixels},{0,angle},
                              Qt::NoButton,Qt::NoModifier,phase,false);
            QCoreApplication::sendEvent(window,&event);
        };
        const auto turningPoint = offset(grid);
        interrupt(15, 2, Qt::NoScrollPhase);
        QTRY_COMPARE(offset(grid), turningPoint - 12);
        wheel(window, start, {0, -120});
        QTRY_VERIFY(offset(grid) > turningPoint);
        // Switching from wheel motion to finger input discards pending travel.
        const auto direct = offset(grid) + 4;
        interrupt(-32, -4, Qt::ScrollUpdate);
        QTest::qWait(230);
        QCOMPARE(offset(grid), direct);
        wheel(window, start, {0, 1200});
        QTRY_COMPARE(offset(grid), 0.);

        QGuiApplication::styleHints()->setWheelScrollLines(1);
        wheel(window, start, {0, -120});
        QTRY_COMPARE(offset(grid), 32.);
        QGuiApplication::styleHints()->setWheelScrollLines(3);
        wheel(window, start, {0, 120});
        QTRY_COMPARE(offset(grid), 0.);
    }

    static void checkBookScroll(QQuickWindow *window, QQuickItem *grid)
    {
        const auto cover = grid->mapToScene({90, 80});
        // Wheel and touchpad travel are independent of the book size.
        wheel(window, cover, {0, -120});
        QTRY_COMPARE(offset(grid), 96.);
        for (auto *item : grid->childItems()) {
            QVERIFY(!item->inherits("QQuickScrollBar"));
            QVERIFY(!item->inherits("QQuickScrollIndicator"));
        }
        QVERIFY(window->grabWindow().save("wheel.png"));
        for (int i = 0; i < 3; ++i)
            wheel(window, cover, {0, -120});
        QTRY_COMPARE(offset(grid), 384.);
        wheel(window, cover, {0, 480});
        QTRY_COMPARE(offset(grid), 0.);

        // During finger gestures trust pixel motion even if it rounds to
        // zero. A horizontal tilt must not add vertical travel.
        wheel(window, cover, {0, -72}, {0, -6}, Qt::ScrollUpdate);
        QCOMPARE(offset(grid), 6.);
        wheel(window, cover, {0, -3}, {}, Qt::ScrollUpdate);
        QCOMPARE(offset(grid), 6.);
        wheel(window, cover, {}, {0, -3});
        QCOMPARE(offset(grid), 9.);
        wheel(window, cover, {60, 0}); // stay below the collection threshold
        QCOMPARE(offset(grid), 9.);
        wheel(window, cover, {-60, 0}, {}, Qt::ScrollEnd);
        wheel(window, cover, {0, -1200});
        QTRY_VERIFY(grid->property("atYEnd").toBool());
        QCOMPARE(offset(grid), grid->property("contentHeight").toReal() - grid->height() + 20);
        QVERIFY(window->grabWindow().save("last-row.png"));

        // Dragging back from the end still moves the books and their ledges.
        const QPoint start = grid->mapToScene({32, 50}).toPoint();
        const auto end = offset(grid);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        for (int i = 1; i <= 6; ++i)
            QTest::mouseMove(window, start + QPoint(0, 22 * i), 15);
        const auto dragged = offset(grid);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(0, 132));
        QVERIFY(dragged < end);
        wheel(window, cover, {0, 1200});
        QTRY_COMPARE(offset(grid), 0);
    }

    static bool hasCover(QQuickItem *item)
    {
        if (item->objectName() == "bookCover" && item->property("sourceSize").toSize().width() > 1)
            return true;
        for (auto *child : item->childItems())
            if (hasCover(child))
                return true;
        return false;
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    app.styleHints()->setWheelScrollLines(3);
    QCoreApplication::setOrganizationName("LibraryTests");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    if (argc != 2)
        return 1;
    ShelfTest test;
    test.qml = QString::fromLocal8Bit(argv[1]);
    return QTest::qExec(&test, 1, argv);
}

#include "main.moc"
