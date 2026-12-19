#include "shelf.h"
#include "readerlaunch.h"
#include "reader.h"
#include "wheelmotion.h"
#include "../epub_fixture.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QEventLoopLocker>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QPainter>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QQuickTextureFactory>
#include <QScopeGuard>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <qpa/qwindowsysteminterface.h>
#include <stop_token>

import library.epub;

static QQuickItem *visibleControl(QQuickItem *item, const QString &name)
{
    if (!item->isVisible()) return nullptr;
    if (item->objectName() == name) return item;
    for (auto *child : item->childItems())
        if (auto *match = visibleControl(child, name)) return match;
    return nullptr;
}

static bool resizeWindow(QQuickWindow *window, QSize size)
{
    // On Wayland the local size changes immediately. An outstanding
    // configure can still restore the old dimensions on the next frame.
    QSignalSpy frames(window, &QQuickWindow::frameSwapped);
    // The reader's Wayland surface includes transparent shadow margins.
    const auto surfaceSize = [&] {
        const auto height = window->property("viewportHeight");
        return size + QSize(0,height.isValid() ? window->height()-height.toInt() : 0);
    };
    int stable = 0;
    for (int i = 0; i < 12; ++i) {
        if (window->size() != surfaceSize()) {
            window->resize(surfaceSize());
            stable = 0;
        }
        window->update();
        if (!frames.wait(500)) {
            stable = 0;
            continue;
        }
        if (window->size() == surfaceSize() && ++stable == 2)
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

    void coverPixels()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        const auto root = temp.filePath(".library");
        Catalog::create(root);
        QImage art(720,1080,QImage::Format_RGB32);
        art.fill(Qt::white);
        QPainter painter(&art);
        painter.setFont(QFont("serif",55,QFont::Normal,true));
        for (int y=120; y<1080; y+=105)
            painter.drawText(55,y,"A Winter Letter");
        painter.end();
        QBuffer buffer;
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(art.save(&buffer,"PNG"));
        const auto path = temp.filePath("cover.epub");
        writeBook(path,buffer.data());
        Catalog(root).importFile({path,"Books"});
        auto *covers = new Covers;
        Shelf shelf(covers);
        QQmlApplicationEngine engine;
        engine.addImageProvider("covers",covers);
        engine.setInitialProperties({{"shelf",QVariant::fromValue(&shelf)}});
        engine.load(QUrl::fromLocalFile(qml));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        QTRY_VERIFY(hasCover(window->contentItem()));
        auto *actions = window->findChild<QQuickItem *>("bookActions");
        QVERIFY(actions);
        const auto check = [&](const QString &name, QSize box) {
            auto *item = visibleControl(window->contentItem(),name);
            QVERIFY(item);
            const auto dpr = window->devicePixelRatio();
            const auto scale = window->property("interfaceScale").toReal()*dpr;
            const QSize pixels = art.size().scaled(box*scale,Qt::KeepAspectRatio);
            QTRY_COMPARE(item->property("sourceSize").toSize(),pixels);
            QTRY_COMPARE(item->property("status").toInt(),1);
            covers->waitForDone();
            const auto file = item->property("source").toUrl().fileName();
            const QImage cache(root+"/cache/covers-v1/"+file+".png");
            QCOMPARE(cache.size(),pixels);
            const auto frame = window->grabWindow();
            const auto bounds = item->mapRectToScene(item->boundingRect());
            QCOMPARE((bounds.size()*dpr).toSize(),pixels);
            const auto origin = bounds.topLeft()*dpr;
            // The binding and the shelf shadow extend only into the margins.
            // A half-pixel origin can round either way, but every stroke in
            // the middle must match a single cached pixel.
            const QRect middle(pixels.width()/4,pixels.height()/3,pixels.width()/2,pixels.height()/3);
            const auto text = cache.copy(middle).convertToFormat(QImage::Format_RGB32);
            bool exact = false;
            for (int x : {qFloor(origin.x()),qCeil(origin.x())})
                for (int y : {qFloor(origin.y()),qCeil(origin.y())})
                    exact |= frame.copy(middle.translated(x,y)).convertToFormat(QImage::Format_RGB32) == text;
            QVERIFY2(exact,qPrintable(name));
        };
        for (double step : {0.,5.,20.}) {
            QVERIFY(QMetaObject::invokeMethod(window,"interfaceBy",Q_ARG(double,step)));
            check("bookCover",{111,150});
            QVERIFY(QMetaObject::invokeMethod(actions,"edit",Q_ARG(QVariant,shelf.entries().first())));
            QTRY_VERIFY(visibleControl(window->contentItem(),"detailCover"));
            check("detailCover",{128,146});
            QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject *>("bookEditor"),"close"));
            QTRY_VERIFY(!visibleControl(window->contentItem(),"detailCover"));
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
        const auto saved = cache + key + "-100x135.png";
        {
            Covers provider;
            provider.setBooks(root,books);
            provider.anticipate({key,key},{100,135});
            provider.waitForDone();
            QCOMPARE(provider.stats().warmed,1);
            QCOMPARE(provider.stats().decoded,1);
            QCOMPARE(provider.stats().written,1);
            QCOMPARE(QImage(saved).size(),QSize(100,130));
            QScopedPointer<QQuickImageResponse> hit(provider.requestImageResponse(key+"-100x135",{}));
            provider.waitForDone();
            QCOMPARE(provider.stats().memory,1);
            QScopedPointer<QQuickTextureFactory> texture(hit->textureFactory());
            QCOMPARE(texture->textureSize(),QSize(100,130));
            provider.anticipate({key},{200,270});
            provider.waitForDone();
            QCOMPARE(provider.stats().decoded,2);
            QCOMPARE(provider.stats().bytes,100*130*4 + 200*260*4);
            // Reversing scroll direction can make just-cancelled art visible.
            // Each replacement must still receive a full cover.
            for (int width = 101; width < 113; ++width) {
                const auto id = key + "-" + QString::number(width) + "x155";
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
            provider.anticipate({key},{100,135});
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
            provider.anticipate({key},{100,135});
            provider.waitForDone();
            QCOMPARE(provider.stats().decoded,1);
            QCOMPARE(QImage(saved).size(),QSize(100,130));
        }
        QVERIFY(QDir(root+"/cache").removeRecursively());
        QVERIFY(QFile::link(temp.path(),root+"/cache"));
        Covers provider;
        provider.setBooks(root,books);
        provider.anticipate({key},{100,135});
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
        // At slow eighth-notch cadence, the next event must arrive before
        // the curve runs out of velocity. Total travel must stay exact.
        for (const double interval : {0.18,0.22}) {
            auto curve = WheelSegment::start({0,0},12,1);
            for (int tick=2; tick<=12; ++tick) {
                const auto last = curve.sample(interval);
                if (tick > 3) QVERIFY(last.velocity > 0.6 * 12 / interval);
                curve = WheelSegment::start(last,12*tick,1,interval);
                QCOMPARE(curve.sample(0).velocity,last.velocity);
                if (tick > 3) {
                    double y = last.position;
                    for (int i=1; i<=12; ++i) {
                        const auto next = curve.sample(interval*i/12).position;
                        QVERIFY(next-y > 0.6 && next-y < 1.4);
                        y = next;
                    }
                }
            }
            QCOMPARE(curve.sample(0.35).position,144.);
        }
        QCOMPARE(WheelSegment::start({0,0},12,1,0.8).duration,0.2);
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
        QSignalSpy requests(&shelf, &Shelf::readerRequested);
        shelf.launch(book.fileId);
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.first().at(1).toString(), catalog.filePath(book.fileId));
        QVERIFY(shelf.entries().first().toMap()["isNew"].toBool());
        shelf.openCalibre(book.fileId);
        QTRY_VERIFY(!shelf.entries().first().toMap()["isNew"].toBool());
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

    void readerLifecycle()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        const auto root = temp.filePath("test.library");
        const auto path = temp.filePath("The Lantern.epub");
        writeNovel(path);
        Catalog::create(root);
        auto *covers = new Covers;
        Shelf shelf(covers);
        ReaderSessions sessions(&shelf);
        QSignalSpy problems(&shelf,&Shelf::problem);
        QQmlApplicationEngine engine;
        engine.addImageProvider("covers",covers);
        engine.setInitialProperties({{"shelf",QVariant::fromValue(&shelf)},
                                     {"sessions",QVariant::fromValue(&sessions)}});
        engine.load(QUrl::fromLocalFile(qml));
        auto *main = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        shelf.open(QUrl::fromLocalFile(root));
        QTRY_VERIFY(!shelf.busy());
        shelf.add({QUrl::fromLocalFile(path)},"Books");
        QTRY_VERIFY(!shelf.busy());
        const auto id = shelf.entries().first().toMap()["fileId"].toString();
        const auto previous = qgetenv("LIBRARY_TEST_QML");
        const auto restore = qScopeGuard([previous] {
            if (previous.isNull()) qunsetenv("LIBRARY_TEST_QML");
            else qputenv("LIBRARY_TEST_QML",previous);
        });
        qputenv("LIBRARY_TEST_QML",QFileInfo(qml).dir().filePath("ReaderWindow.qml").toUtf8());
        shelf.launch(id);
        QTRY_VERIFY(!sessions.empty());
        QTRY_VERIFY(!shelf.entries().first().toMap()["isNew"].toBool() || !problems.isEmpty());
        QVERIFY2(problems.isEmpty(),"Reader child failed");
        shelf.launch(id);
        QTest::qWait(70);
        QCOMPARE(sessions.findChildren<QProcess *>().size(),1);
        QVERIFY(main->close());
        QVERIFY(!main->isVisible());
        QTRY_VERIFY(sessions.empty());
        QVERIFY(!main->isVisible());
        QVERIFY(problems.isEmpty());
    }

    void readerLocations()
    {
        ReadingIndex index;
        index.starts = {0,4,4,4,8,12};
        index.text = "BookTextBookText";
        index.spinePages = {1,3,4,5};
        // Identical text in two sections, with two intervening plates.
        for (int i=1; i<=6; ++i) QCOMPARE(index.pageAt(index.location(i)),i);
        QCOMPARE(index.pageAt("text-v1:4:2:2:TextBookText"),2);
        QCOMPARE(index.pageAt("mupdf-v1:4"),4);

        ReadingIndex split;
        split.pages = {"By the lantern", "2-27 came into view"};
        split.starts = {0,12};
        split.text = "Bythelantern227cameintoview";
        split.spinePages = {1};
        auto matches = split.search("lantern 2-27");
        QCOMPARE(matches.size(),1);
        QCOMPARE(matches.first().toMap()["page"].toInt(),1);
        QCOMPARE(split.pageAt(matches.first().toMap()["location"].toString()),1);
        std::stop_source stop;
        stop.request_stop();
        QVERIFY(split.search("lantern",stop.get_token()).isEmpty());
        split.spinePages << 2;
        QVERIFY(split.search("lantern 2-27").isEmpty());
        const auto saved = index.location(6,1);
        index.starts = {0,4,4,4,8,12,16,20};
        index.text = "BookTextBookTextBookText";
        index.spinePages = {1,3,4,7};
        QCOMPARE(index.pageAt(saved),8);
        index.spinePages.clear();
        QCOMPARE(index.pageAt(saved),6);
    }

    void reader()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath("Test shelf.library");
        const auto path = temp.filePath("The Lantern.epub");
        writeNovel(path);
        Catalog::create(root);
        Catalog db(root);
        const auto id = db.importFile({path,"Books"});

        // As in production, every book gets one Qt process and one Vulkan
        // device. Reopen against the state left on disk after the last exit.
        const auto read = [&](QString scenario, QString file, bool managed = true) {
            QJsonObject book{{"path",managed ? db.filePath(file) : file}};
            if (managed) {
                book.insert("fileId",file);
                book.insert("libraryId",db.id());
                book.insert("libraryRoot",root);
                book.insert("bookTitle","The Lantern");
                book.insert("author","Elaine Grey");
            }
            QProcess child;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert("XDG_CONFIG_HOME",temp.path());
            child.setProcessEnvironment(env);
            child.setProcessChannelMode(QProcess::ForwardedChannels);
            child.start(QCoreApplication::applicationFilePath(),{"--reader-test",qml,scenario,
                QString::fromUtf8(QJsonDocument(book).toJson(QJsonDocument::Compact))});
            return child.waitForFinished() && child.exitStatus()==QProcess::NormalExit && !child.exitCode();
        };
        QVERIFY(read("turnAndReflow",id));
        QVERIFY(read("resume",id));
        QVERIFY(Catalog(root).readingPosition(id).locator.startsWith("epubcfi(/8/2/"));
        QCOMPARE(Catalog(root).readerMarks(id).size(),1);
        // Calibre has advanced in a different viewer. Use only the matching
        // sidecar and leave both the stored Library cursor and EPUB alone.
        const auto viewer = temp.filePath("calibre/viewer/annots");
        QVERIFY(QDir().mkpath(viewer));
        const auto key = QCryptographicHash::hash(Catalog(root).filePath(id).toUtf8(),QCryptographicHash::Sha256).toHex();
        QFile sidecar(viewer+"/"+key+".json");
        QVERIFY(sidecar.open(QIODevice::WriteOnly));
        const auto stamp = QDateTime::currentDateTimeUtc().addSecs(30).toString(Qt::ISODateWithMs);
        sidecar.write(QString(R"json([{"type":"last-read","pos_type":"epubcfi","pos":"epubcfi(/10/2/4/4/1:21)","timestamp":"%1"}])json").arg(stamp).toUtf8());
        sidecar.close();
        QVERIFY(read("calibre",id));
        // A different edition has its own position. Calibre stored a text
        // offset in spine item three. It remains readable after a local turn.
        const auto other = temp.filePath("Right to left.epub");
        writeNovel(other,true);
        const auto rtlId = db.importFile({other,"Books"});
        QVERIFY(rtlId != id);
        QVERIFY(read("rightToLeft",rtlId));
        QTRY_VERIFY(db.readingPosition(rtlId).locator.startsWith("epubcfi(/8/2/"));
        QCOMPARE(db.books().first().locator, "epubcfi(/6/2/4/4/1:21)");
        QFile originalBook(other), managed(db.filePath(rtlId));
        QVERIFY(originalBook.open(QIODevice::ReadOnly) && managed.open(QIODevice::ReadOnly));
        QCOMPARE(managed.readAll(),originalBook.readAll());

        // An EPUB without embedded progress stays byte-identical.
        const auto loose = temp.filePath("Loose #1 & 50%.epub");
        writeNovel(loose,false,7);
        QFile raw(loose);
        QVERIFY(raw.open(QIODevice::ReadOnly));
        const auto bytes = raw.readAll();
        raw.close();
        QVERIFY(read("looseBook",loose,false));
        const auto renamed = temp.filePath("Moved.epub");
        QVERIFY(raw.rename(renamed));
        QVERIFY(raw.open(QIODevice::ReadOnly));
        QCOMPARE(raw.readAll(),bytes);
        QVERIFY(read("movedBook",renamed,false));
        // A pre-existing Calibre position travels with a loose EPUB. A
        // local bookmark follows its new digest but never enters the book.
        QVERIFY(read("rightToLeft",other,false));
        const auto updated = readEpub(other);
        QCOMPARE(updated.locator,"epubcfi(/8/2/4/2/1:0)");
        QVERIFY(updated.timestamp > "2025-01-01T12:30:00Z");
        QVERIFY(read("portableResume",other,false));
        QCOMPARE(readEpub(other).timestamp,updated.timestamp);
        const auto replaced = temp.filePath("Concurrent.epub");
        writeNovel(replaced,true,6);
        QVERIFY(read("replaceWhileReading",replaced,false));
        QCOMPARE(readEpub(replaced,false,true).spine.size(),7);
        QCOMPARE(readEpub(replaced).locator,"epubcfi(/6/2/4/4/1:21)");
        const auto novel = temp.filePath("Passages.epub");
        writeNovel(novel,false,3,40);
        QVERIFY(read("passage",novel,false));
        QVERIFY(read("passageResume",novel,false));
        QVERIFY(read("automaticSize",novel,false));
        QVERIFY(read("themeResume",novel,false));
        QCOMPARE(db.books().size(),2);
        const auto broken = temp.filePath("Unresolved.epub");
        writeChapters(broken,{"<p>Chapter One</p>","<p>Chapter Two</p>"},0,{},"epubcfi(/20/2/4/2/1:0)");
        QVERIFY(read("recoverPosition",broken,false));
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
        const auto area = window->screen()->availableGeometry().size();
        const auto factor = std::min({2., area.width()*0.90/1036, area.height()*0.81/838});
        const auto opening = QSize(1036,838)*factor;
        QCOMPARE(window->size(),opening.expandedTo(window->minimumSize()));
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
        auto subject = shelf.entries().first().toMap();
        subject["epub"] = true;
        actions->setProperty("subject",subject);
        QTRY_VERIFY(context->property("height").toReal() >= 6*45);
        QTest::qWait(50);
        QVERIFY(window->grabWindow().save("epub-context.png"));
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
        // A concurrent preferred-file change must not redirect the pending
        // cover edit to another edition with the very same shelf artwork.
        const auto draft = actions->property("subject").toMap();
        QVERIFY(!draft.value("fileId").toString().isEmpty());
        auto otherFile = draft;
        otherFile["fileId"] = "different-file";
        otherFile["revision"] = draft.value("revision").toLongLong()+1;
        QVERIFY(QMetaObject::invokeMethod(editor,"refresh",Q_ARG(QVariant,otherFile)));
        QCOMPARE(actions->property("subject").toMap()["fileId"],draft.value("fileId"));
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

class ReaderTest final : public QObject {
    Q_OBJECT
public:
    QString qml;
    QVariantMap book;
private:
    QQmlApplicationEngine engine;
    QSignalSpy warnings{&engine,&QQmlEngine::warnings};
    QPointer<QQuickWindow> view;
    int first() const { return view->property("first").toInt(); }
    int target() const { return view->property("destination").toInt(); }
    QQuickItem *control(const QString &name) const { return visibleControl(view->contentItem(),name); }
    void click(const QString &name)
    {
        QTRY_VERIFY2(control(name),qPrintable(name));
        auto *item = control(name);
        QTest::mouseClick(view,Qt::LeftButton,{},item->mapToScene(item->boundingRect().center()).toPoint());
    }
    void openMenu(QPoint point)
    {
        QTest::mouseClick(view,Qt::RightButton,{},point);
        QTRY_VERIFY(control("readerFullscreen"));
    }
    void checkInk(const QImage &frame, const QImage &page)
    {
        // The fixture prints black on transparent paper. Check partial strokes
        // through both the leaf sampler and the final page-turn shader.
        const auto dpr = frame.devicePixelRatio();
        const QSize pixels = view->property("pageLayout").toSize() * (view->property("pageUnit").toReal()*dpr);
        const int samples = page.size() == pixels ? 1 : 2;
        QCOMPARE(page.size(),pixels*samples);
        const QSize spread = view->property("spreadPixels").toSize();
        const auto cover = view->property("coverRect").toRect();
        const QPoint origin = (cover.topLeft() + QPoint(view->property("insetX").toInt(),
                                                       view->property("insetY").toInt()))*dpr
            + QPoint(qRound((spread.width()/2.0-pixels.width())/2),qRound(view->property("textTop").toReal()*dpr));
        const auto *scrubber = control("pageScrubber");
        QVERIFY(scrubber);
        QVERIFY(origin.y()+pixels.height() <= qRound(scrubber->mapToScene(QPointF()).y()*dpr)+1);
        int edges = 0;
        double error = 0;
        for (int y=pixels.height()/6; y<3*pixels.height()/4; ++y) {
            for (int x=pixels.width()/6; x<5*pixels.width()/6; ++x) {
                int coverage = 0;
                for (int j=0; j<samples; ++j)
                    for (int i=0; i<samples; ++i)
                        coverage += qAlpha(page.pixel(x*samples+i,y*samples+j));
                const int full = 255*samples*samples;
                if (coverage == 0 || coverage == full) continue;
                const double paper = 248.0*(full-coverage)/full;
                error += qAbs(qGray(frame.pixel(origin+QPoint(x,y)))-paper);
                ++edges;
            }
        }
        QVERIFY(edges > 100);
        QVERIFY2(error/edges < 2,qPrintable(QString::number(error/edges)));
    }
private slots:
    void initTestCase()
    {
        engine.setInitialProperties(book);
        engine.load(QUrl::fromLocalFile(QFileInfo(qml).dir().filePath("ReaderWindow.qml")));
        view = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(view && QTest::qWaitForWindowExposed(view));
        QVERIFY(view->flags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(!view->transientParent());
        QVERIFY(!QIcon(":/resources/icons/library-reader.svg").pixmap(64).isNull());
        QTRY_VERIFY(view->property("ready").toBool() || control("acceptRecovery") || !view->property("failure").toString().isEmpty());
        const auto error = view->property("failure").toString();
        QVERIFY2(error.isEmpty(),qPrintable(error));
        QCOMPARE(view->property("managed").toBool(),book.contains("fileId"));
        focusForInput(view);
    }

    void recoverPosition()
    {
        QTRY_VERIFY(control("acceptRecovery"));
        QVERIFY(!view->property("canTurn").toBool());
        QTest::qWait(60);
        QVERIFY(view->grabWindow().save("position-recovery.png"));
        click("acceptRecovery");
        QTRY_VERIFY(view->property("ready").toBool());
        QVERIFY(!control("acceptRecovery"));
    }

    void turnAndReflow()
    {
        QCOMPARE(view->property("columns").toInt(),2);
        QVERIFY(view->property("total").toInt() >= 5);
        QTest::keyClick(view,Qt::Key_Left);
        QCOMPARE(target(),0);
        const auto paper = view->property("coverRect").toRect().center();
        QTest::wheelEvent(view,paper,{0,120});
        QTest::wheelEvent(view,paper,{120,0});
        QTest::wheelEvent(view,paper,{0,-120},{0,-15},Qt::NoModifier,Qt::ScrollUpdate);
        QTest::wheelEvent(view,paper,{0,-120},{},Qt::ControlModifier);
        QCOMPARE(target(),0);
        // A high-resolution mouse can report eight events per notch. Opposing
        // motion cancels and accompanying pixel deltas must not count twice.
        QTest::wheelEvent(view,paper,{0,-60});
        QTest::wheelEvent(view,paper,{0,60});
        for (int i = 0; i < 7; ++i)
            QTest::wheelEvent(view,paper,{0,-15},{0,-2});
        QCOMPARE(target(),0);
        QTest::wheelEvent(view,paper,{0,-15},{0,-2});
        QTRY_COMPARE(first(),3);
        for (int i = 0; i < 4; ++i)
            QTest::wheelEvent(view,paper,{0,30});
        QTRY_COMPARE(first(),1);
        QTest::wheelEvent(view,paper,{0,-90});
        openMenu(paper);
        QTest::wheelEvent(view,paper,{0,-120});
        QTest::keyClick(view,Qt::Key_Escape);
        QTRY_VERIFY(view->property("canTurn").toBool());
        QTest::wheelEvent(view,paper,{0,-60});
        QCOMPARE(target(),0);
        QTest::wheelEvent(view,paper,{0,-120},{0,-15});
        QTRY_COMPARE(first(),3);
        QTest::wheelEvent(view,paper,{0,120});
        QTRY_COMPARE(first(),1);
        QTest::keyClick(view,Qt::Key_Right);
        QTRY_COMPARE(first(),3);
        QTest::keyClick(view,Qt::Key_Left);
        QTRY_COMPARE(first(),1);
        QTest::qWait(70);
        const auto original = view->grabWindow();
        QVERIFY(original.save("reader-spread.png"));
        auto *controls = view->findChild<QQuickItem *>("readerControls");
        auto *document = view->findChild<ReaderDocument *>("readerDocument");
        QVERIFY(controls && document);
        const QRect cover = view->property("coverRect").toRect();
        checkInk(original,document->image(1));
        QCOMPARE(view->mask().boundingRect(),cover);
        const auto captureCover = [&](const QImage &frame, int theme) {
            const auto dpr = frame.devicePixelRatio();
            const auto book = frame.copy(QRect(cover.topLeft()*dpr,cover.size()*dpr));
            QVERIFY(book.save(QStringLiteral("reader-cover-%1.png").arg(theme)));
            const auto scale = dpr*view->property("paperScale").toReal();
            const auto gutter = [&](int offset) {
                return qGray(book.pixel(book.width()/2+qRound(offset*scale),qRound(49*scale)));
            };
            // Compare with the blank paper of this theme. Even the narrow
            // crease should retain most of the page's brightness.
            const int flat = gutter(42);
            QVERIFY(gutter(0) < flat);
            QVERIFY(gutter(0)*5 >= flat*4);
            QVERIFY(qAbs(gutter(-12)-gutter(12)) < 5);
            // Count coverage across the antialiased foot instead of relying
            // on the location of a particular fractional pixel.
            const auto foot = [&](int x) {
                int coverage = 0;
                const int bottom = qRound((cover.bottom()+1)*dpr);
                for (int y=bottom-qCeil(3*scale); y<=bottom; ++y)
                    coverage += qAlpha(frame.pixel(qRound((cover.left()+x)*dpr),y));
                return coverage;
            };
            QVERIFY(foot(cover.width()/2) > foot(cover.width()/8)+100*scale);
        };
        captureCover(original,0);
        // The gutter ends at the paper. The cloth is raised between two
        // recessed joints, and only the bottom cut exposes the red lining.
        const auto hinge = [&](int x, int y) {
            const auto scale = view->property("paperScale").toReal();
            const QPointF pos(cover.x()+cover.width()*0.5+x*scale,
                              (y < 0 ? cover.bottom()+1 : cover.top())+y*scale);
            return original.pixelColor((pos*original.devicePixelRatio()).toPoint());
        };
        for (int y : {3,-3}) {
            QVERIFY(hinge(0,y).lightness() > hinge(-23,y).lightness());
            QVERIFY(hinge(0,y).lightness() > hinge(23,y).lightness());
        }
        const auto lining = hinge(0,-11);
        QVERIFY(lining.red() > lining.green()+30);
        QVERIFY(hinge(0,6).green() > lining.green()+20);
        // Tapping a line a fifth of the way in toggles the chrome. A
        // deliberate drag from the same point still lifts the sheet.
        const QPoint line(cover.right()-cover.width()/5,cover.center().y());
        QTest::mousePress(view,Qt::LeftButton,{},line);
        QCOMPARE(target(),0);
        QTest::mouseRelease(view,Qt::LeftButton,{},line);
        QVERIFY(!controls->property("shown").toBool());
        openMenu(cover.bottomRight()-QPoint(18,18));
        click("readerToggleControls");
        QTRY_VERIFY(controls->property("shown").toBool());
        QTest::mousePress(view,Qt::LeftButton,{},line);
        QTest::mouseMove(view,line-QPoint(120,0));
        QTRY_VERIFY(view->property("dragging").toBool());
        QTest::mouseMove(view,line);
        QTest::mouseRelease(view,Qt::LeftButton,{},line);
        QTRY_COMPARE(target(),0);
        QVERIFY(controls->property("shown").toBool());
        QCOMPARE(first(),1);
        QTest::mouseClick(view,Qt::LeftButton,{},QPoint(cover.right()-45,line.y()));
        QTRY_COMPARE(first(),3);
        QTest::mouseClick(view,Qt::LeftButton,{},QPoint(cover.left()+45,line.y()));
        QTRY_COMPARE(first(),1);
        auto *sheet = visibleControl(view->contentItem(),"bookSheet");
        auto *contents = visibleControl(view->contentItem(),"readerContents");
        auto *scrub = visibleControl(view->contentItem(),"pageScrubber");
        QVERIFY(sheet && contents && scrub);
        QVERIFY(!view->findChild<QObject *>("readerLibrary"));
        QCOMPARE(contents->x(),controls->property("margin").toReal());
        const int half = scrub->property("half").toInt();
        const auto dot = [scrub](int i) { return visibleControl(scrub,"readerDot"+QString::number(i)); };
        QVERIFY(dot(half-1) && dot(half) && dot(half+1) && dot(half+2));
        QCOMPARE(dot(half-1)->y(),dot(half)->y());
        QVERIFY(dot(half)->y()<dot(half+1)->y() && dot(half+1)->y()<dot(half+2)->y());
        QVERIFY(dot(half)->opacity()<dot(half+1)->opacity());
        QTest::mouseMove(view,contents->mapToScene(contents->boundingRect().center()).toPoint());
        QTRY_VERIFY(visibleControl(controls,"readerHint"));
        QVERIFY(view->grabWindow().save("reader-hint.png"));
        QTest::keyClick(view,Qt::Key_T,Qt::ControlModifier);
        QTRY_VERIFY(!visibleControl(controls,"readerHint"));
        QCOMPARE(sheet->property("binding").toReal(),0.5);
        auto *left = visibleControl(controls,"directoryLeaf0");
        auto *right = visibleControl(controls,"directoryLeaf1");
        QVERIFY(left && right);
        QVERIFY(left->x()+left->width() < cover.width()/2 && right->x() > cover.width()/2);
        QTest::qWait(90);
        const auto directory = view->grabWindow();
        QVERIFY(directory.save("reader-directory.png"));
        const int center = original.width()/2;
        QCOMPARE(original.copy(center-5,0,10,original.height()),directory.copy(center-5,0,10,directory.height()));
        QTest::keyClick(view,Qt::Key_Escape);
        for (int theme : {1,2,3,4,5}) {
            view->setProperty("theme",theme);
            QTest::qWait(90);
            const auto frame = view->grabWindow();
            captureCover(frame,theme);
            if (theme == 2) {
                QVERIFY(frame.save("reader-night.png"));
                const QPoint board = (cover.topLeft()+QPoint(4,100))*frame.devicePixelRatio();
                QVERIFY(qGray(frame.pixel(board)) < qGray(original.pixel(board))/2);
            }
        }
        view->setProperty("theme",0);
        const auto start = scrub->mapToScene({12,scrub->height()/2}).toPoint();
        QTest::mousePress(view,Qt::LeftButton,{},start);
        QTest::mouseMove(view,start+QPoint(scrub->width()-24,0));
        QTRY_COMPARE(scrub->property("preview").toInt(),view->property("total").toInt());
        auto *preview = visibleControl(controls,"pagePreview");
        QVERIFY(preview && preview->x()+preview->width()<=scrub->width());
        QTest::qWait(60);
        QVERIFY(view->grabWindow().save("reader-preview.png"));
        QTest::mouseMove(view,start);
        QTest::mouseRelease(view,Qt::LeftButton,{},start);
        QCOMPARE(first(),1);
        const QPoint from = cover.bottomRight()-QPoint(30,64);
        QTest::mousePress(view,Qt::LeftButton,{},from);
        QTest::mouseMove(view,from-QPoint(332,224));
        QTRY_VERIFY(view->property("amount").toReal() > 0.25);
        QTest::qWait(65);
        const auto curl = view->grabWindow();
        QVERIFY(curl.save("reader-curl.png"));
        QVERIFY(curl != original);
        // At this point the roll is still well clear of both ends of the
        // spine. Its seated half must keep the same curved cut and lighting.
        const auto checkGutter = [&](const QImage &frame) {
            QCOMPARE(frame.size(),original.size());
            const auto dpr = frame.devicePixelRatio();
            const int center = frame.width()/2;
            const int radius = qRound(16*dpr);
            for (const int y0 : {cover.top()+3,cover.bottom()-13}) {
                int delta = 0;
                for (int y=qRound(y0*dpr); y<qRound((y0+11)*dpr); ++y)
                    for (int x=center-radius; x<center+radius; ++x)
                        delta = qMax(delta,qAbs(qGray(frame.pixel(x,y))-qGray(original.pixel(x,y))));
                QVERIFY2(delta < 8,qPrintable(QString("Gutter at y=%1 changed by %2").arg(y0).arg(delta)));
            }
        };
        checkGutter(curl);
        // A horizontal turn puts blank paper across the centerfold. The
        // dark line underneath must not be projected onto the lifted leaf.
        QTest::mouseMove(view,from-QPoint(qRound(cover.width()*0.70),0));
        QTest::qWait(70);
        const auto across = view->grabWindow();
        QVERIFY(across.save("reader-across.png"));
        const auto luminance = [&](int dx) {
            const auto pos = QPoint(cover.center().x()+dx,cover.top()+49);
            return qGray(across.pixel(pos*across.devicePixelRatio()));
        };
        QVERIFY(luminance(0) > 210);
        QVERIFY(qAbs(2*luminance(0)-luminance(-48)-luminance(48)) < 6);
        QTest::mouseMove(view,from);
        QTest::mouseRelease(view,Qt::LeftButton,{},from);
        QTRY_COMPARE(target(),0);
        QCOMPARE(first(),1);
        QTest::mousePress(view,Qt::LeftButton,{},from);
        const QPoint end = cover.topLeft()+QPoint(349,437);
        QTest::mouseMove(view,end);
        QTest::qWait(70);
        const auto raised = view->grabWindow();
        QVERIFY(raised.save("reader-turn.png"));
        int outside = 0, anti = 0;
        const auto top = qRound(cover.top()*raised.devicePixelRatio());
        for (int y=0; y<top; ++y) {
            for (int x=0; x<raised.width(); ++x) {
                const int alpha = qAlpha(raised.pixel(x,y));
                outside += alpha > 0;
                anti += alpha > 0 && alpha < 255;
            }
        }
        QVERIFY(outside > 100);
        QVERIFY(anti > 10);
        // A pull from the upper half can carry the opposite tip well past
        // the former 62-point margin without pinning it to the surface.
        QTest::mouseMove(view,from);
        QTest::mouseRelease(view,Qt::LeftButton,{},from);
        QTRY_COMPARE(target(),0);
        const QPoint upper = cover.topRight()+QPoint(-30,cover.height()/5);
        QTest::mousePress(view,Qt::LeftButton,{},upper);
        const QPoint steep = upper - QPoint(cover.width()*0.58,cover.height()/2);
        QTest::mouseMove(view,steep);
        QTest::qWait(80);
        const auto corner = view->grabWindow();
        QVERIFY(corner.save("reader-corner.png"));
        int tip = top;
        for (int y=0; y<tip; ++y)
            for (int x=0; x<corner.width(); ++x)
                if (qAlpha(corner.pixel(x,y)) > 128) { tip = y; break; }
        QVERIFY(tip > 0);
        QVERIFY(top-tip > cover.height()*corner.devicePixelRatio()*0.1);
        const QPoint fullyPulled(cover.left(),steep.y());
        QTest::mouseMove(view,fullyPulled);
        QTest::qWait(70);
        QVERIFY(view->grabWindow().save("reader-spine.png"));
        QCOMPARE(view->mask().boundingRect(),cover);
        QTest::mouseRelease(view,Qt::LeftButton,{},fullyPulled);
        QTRY_COMPARE(first(),3);
        const QPoint leftFrom(cover.left()+30,from.y());
        QTest::mousePress(view,Qt::LeftButton,{},leftFrom);
        QTest::mouseMove(view,leftFrom+QPoint(332,-224));
        QTRY_VERIFY(view->property("amount").toReal() > 0.25);
        QTest::qWait(65);
        checkGutter(view->grabWindow());
        QTest::mouseMove(view,leftFrom);
        QTest::mouseRelease(view,Qt::LeftButton,{},leftFrom);
        QTRY_COMPARE(target(),0);
        QCOMPARE(first(),3);
        QVERIFY(resizeWindow(view,{618,872}));
        QCOMPARE(view->property("columns").toInt(),1);
        QCOMPARE(first(),3);
        focusForInput(view);
        QTest::keyClick(view,Qt::Key_Right);
        QTRY_COMPARE(first(),4);
        QTest::qWait(70);
        QVERIFY(view->grabWindow().save("reader-single.png"));
        QTest::keyClick(view,Qt::Key_D,Qt::ControlModifier);
        QTRY_COMPARE(document->property("marks").toList().size(),1);
        QTest::keyClick(view,Qt::Key_T,Qt::ControlModifier);
        QTRY_VERIFY(controls->property("directory").toBool());
        QTest::qWait(100);
        QVERIFY(view->grabWindow().save("reader-contents.png"));
        QCOMPARE(document->property("contents").toList().size(),5);
        QCOMPARE(document->property("contents").toList().last().toMap()["label"].toString(),"Index");
        QTest::keyClick(view,Qt::Key_Escape);
        QTest::keyClick(view,Qt::Key_F,Qt::ControlModifier);
        QTRY_COMPARE(controls->property("panel").toString(),"search");
        QTest::keyClick(view,Qt::Key_N);
        QTest::keyClick(view,Qt::Key_O);
        QTest::qWait(240);
        QVERIFY(view->grabWindow().save("reader-search.png"));
        QTest::keyClick(view,Qt::Key_Escape);
        click("readerAppearance");
        QTRY_COMPARE(controls->property("panel").toString(),"appearance");
        QTest::qWait(100);
        QVERIFY(view->grabWindow().save("reader-appearance.png"));
        const auto captureType = [&](const QString &name) {
            auto *panel = control("readerPopover");
            QVERIFY(panel);
            const auto frame = view->grabWindow();
            const auto rect = panel->mapRectToScene(panel->boundingRect()).adjusted(-7,-20,7,9);
            const auto scale = frame.devicePixelRatio();
            QVERIFY(frame.copy(QRectF(rect.topLeft()*scale,rect.size()*scale).toAlignedRect()).save(name));
        };
        captureType("reader-font-default.png");
        const int originalSize = view->property("textSize").toInt();
        auto *sizeLabel = control("readerResetText");
        QVERIFY(sizeLabel && control("readerDefaultSize"));
        QCOMPARE(sizeLabel->property("text").toString(),QString::number(originalSize)+" pt");
        const auto aligned = [&](const char *button, const char *theme) {
            auto *a = control(button);
            auto *b = control(theme);
            return a && b && a->width() == b->width() && a->mapToScene(QPointF{}).x() == b->mapToScene(QPointF{}).x();
        };
        QVERIFY(aligned("readerSmaller","readerTheme0"));
        QVERIFY(aligned("readerResetText","readerTheme1"));
        QVERIFY(aligned("readerLarger","readerTheme3"));
        click("readerLarger");
        QCOMPARE(view->property("textSize").toInt(),originalSize+1);
        QCOMPARE(sizeLabel->property("text").toString(),QString::number(originalSize+1)+" pt");
        QVERIFY(!control("readerDefaultSize"));
        QCOMPARE(sizeLabel->property("hint").toString(),"Reset to "+QString::number(originalSize)+" pt");
        QTRY_VERIFY(view->property("ready").toBool());
        captureType("reader-font-adjusted.png");
        QTest::mouseMove(view,sizeLabel->mapToScene(sizeLabel->boundingRect().center()).toPoint());
        QTRY_VERIFY(control("readerHint"));
        const auto location = document->location();
        const auto pageCount = document->count();
        const auto imageKey = document->image(document->position()).cacheKey();
        const auto swatch = [&](int key) { return control("readerTheme"+QString::number(key)); };
        QSet<QRgb> papers;
        for (const int theme : {1,3,2,4,5,0}) {
            const bool dark = theme == 2 || theme == 4 || theme == 5;
            click("readerTheme"+QString::number(theme));
            QTRY_VERIFY(!control("readerHint"));
            QCOMPARE(view->property("theme").toInt(),theme);
            for (int key = 0; key < 6; ++key) {
                QVERIFY(swatch(key));
                QCOMPARE(swatch(key)->property("highlighted").toBool(),key == theme);
            }
            QCOMPARE(swatch(theme)->y(),swatch(dark ? 2 : 0)->y());
            QVERIFY(swatch(2)->y() >= swatch(0)->height());
            QTest::qWait(60);
            const auto frame = view->grabWindow();
            auto *panel = control("readerPopover");
            QVERIFY(panel);
            const auto point = panel->mapToScene({7,50})*frame.devicePixelRatio();
            QCOMPARE(frame.pixelColor(point.toPoint()),QColor(dark ? "#333333" : "#f1eee5"));
            const auto margin = controls->mapToScene({48,controls->height()/2});
            const auto paper = frame.pixel((margin*frame.devicePixelRatio()).toPoint());
            QCOMPARE(qGray(paper)<128,dark);
            papers.insert(paper);
            QCOMPARE(document->location(),location);
            QCOMPARE(document->count(),pageCount);
            QCOMPARE(document->image(document->position()).cacheKey(),imageKey);
            QCOMPARE(view->property("textSize").toInt(),originalSize+1);
            QVERIFY(frame.save(QString("reader-type-%1.png").arg(theme)));
        }
        QCOMPARE(papers.size(),6);
        click("readerSmaller");
        QCOMPARE(view->property("textSize").toInt(),originalSize);
        QTRY_VERIFY(view->property("ready").toBool());
        QVERIFY(!view->property("automaticTextSize").toBool());
        QTest::keyClick(view,Qt::Key_0,Qt::ControlModifier);
        QVERIFY(view->property("automaticTextSize").toBool());
        QTest::keyClick(view,Qt::Key_Escape);
        view->setProperty("textSize",29);
        QTRY_VERIFY(view->property("total").toInt()>5 && view->property("ready").toBool());
        QVERIFY(first()>4);
        QCOMPARE(document->property("marks").toList().first().toMap()["page"].toInt(),first());
        QTest::qWait(80);
        QVERIFY(view->grabWindow().save("reader-large.png"));
        view->setProperty("textSize",19);
        QTRY_COMPARE(first(),4);
        openMenu(view->property("coverRect").toRect().center());
        QTRY_COMPARE(controls->property("panel").toString(),"window");
        QTest::qWait(100);
        QVERIFY(view->grabWindow().save("reader-menu.png"));
        click("readerFullscreen");
        QTRY_COMPARE(view->visibility(),QWindow::FullScreen);
        QTRY_COMPARE(view->height(),view->property("viewportHeight").toInt());
        QTRY_COMPARE(view->property("coverRect").toRect(),QRect(QPoint(),view->size()));
        QCOMPARE(view->property("textSize").toInt(),19);
        QCOMPARE(view->color().alpha(),0);
        QTest::qWait(400);
        QTRY_VERIFY(view->property("ready").toBool());
        QVERIFY(view->grabWindow().save("reader-fullscreen.png"));
        focusForInput(view);
        openMenu(view->property("coverRect").toRect().center());
        QVERIFY(!control("readerResetWindow"));
        QTest::keyClick(view,Qt::Key_Escape);
        QTRY_VERIFY(!control("readerFullscreen"));
        QCOMPARE(view->visibility(),QWindow::FullScreen);
        QTest::keyClick(view,Qt::Key_F11);
        QTRY_COMPARE(view->visibility(),QWindow::Windowed);
        QCOMPARE(view->color().alpha(),0);
        QTRY_COMPARE(view->width(),618);
        QTRY_COMPARE(view->property("viewportHeight").toInt(),872);
        QTRY_COMPARE(view->mask().boundingRect(),view->property("coverRect").toRect());
        QTRY_COMPARE(first(),4);
        QTest::keyClick(view,Qt::Key_Escape);
        QTRY_VERIFY(!view->isVisible());
    }

    void resume()
    {
        QCOMPARE(first(),3);
        QVERIFY(resizeWindow(view,{618,872}));
        QCOMPARE(first(),4);
    }

    void calibre() { QCOMPARE(first(),5); }

    void rightToLeft()
    {
        QCOMPARE(view->property("columns").toInt(),1);
        QCOMPARE(first(),3);
        focusForInput(view);
        QTest::wheelEvent(view,view->property("coverRect").toRect().center(),{0,-120});
        QTRY_COMPARE(first(),4);
        QTest::keyClick(view,Qt::Key_Left);
        QTRY_COMPARE(first(),5);
        QTest::keyClick(view,Qt::Key_Left);
        QCOMPARE(target(),0);
        QTest::keyClick(view,Qt::Key_Right);
        QTRY_COMPARE(first(),4);
        if (book.value("fileId").toString().isEmpty())
            view->findChild<ReaderDocument *>()->mark(4,"note","Local only");
    }

    void portableResume()
    {
        QCOMPARE(first(),4);
        QCOMPARE(view->findChild<ReaderDocument *>()->marks().size(),1);
    }

    void replaceWhileReading()
    {
        QCOMPARE(first(),3);
        QTest::keyClick(view,Qt::Key_Left);
        QTRY_COMPARE(first(),4);
        const auto path = book.value("path").toString();
        QVERIFY(QFile::rename(path,path+".old"));
        writeNovel(path,true,7);
    }

    void looseBook()
    {
        QCOMPARE(view->title(),"The Lantern");
        QVERIFY(!visibleControl(view->contentItem(),"readerLibrary"));
        QTest::keyClick(view,Qt::Key_Right);
        QTRY_COMPARE(first(),3);
        QTest::keyClick(view,Qt::Key_D,Qt::ControlModifier);
        QFile file(book.value("path").toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto state = QFileInfo(QSettings().fileName()).dir().filePath("reader/"+
            QCryptographicHash::hash(file.readAll(),QCryptographicHash::Sha256).toHex()+".ini");
        QTRY_COMPARE(QSettings(state,QSettings::IniFormat).value("marks").toList().size(),1);
    }

    void passage()
    {
        auto *doc = view->findChild<ReaderDocument *>();
        QVERIFY(doc);
        const auto count = doc->count();
        const QString term = "Lantern 2-27";
        QSignalSpy hits(doc,&ReaderDocument::found);
        doc->search(term);
        QTRY_COMPARE(hits.size(),1);
        const auto hit = hits.takeFirst().first().toList().value(0).toMap();
        const auto location = hit["location"].toString();
        QVERIFY(location.startsWith("text-v2:2:"));
        QVERIFY(location.contains(":Lantern227"));
        doc->jump(hit["page"].toInt(),location);
        // Change type before the jump's raster has necessarily arrived.
        view->setProperty("textSize",28);
        QVERIFY(doc->displayable());
        QTRY_VERIFY(doc->available() && doc->count()>count);
        QCOMPARE(doc->location(),location);
        doc->mark(doc->position(),"bookmark","Lantern");
        const int largePage = doc->position();
        const auto largeImage = doc->image(largePage).cacheKey();
        view->setProperty("textSize",24);
        QTRY_VERIFY(doc->available());
        QCOMPARE(doc->location(),location);
        // Supersede another layout before its worker can publish anything.
        // Restoring the last spread requires no new raster or cursor write.
        view->setProperty("textSize",30);
        view->setProperty("textSize",28);
        QVERIFY(doc->available());
        QCOMPARE(doc->position(),largePage);
        QCOMPARE(doc->image(largePage).cacheKey(),largeImage);
        QCOMPARE(doc->location(),location);
        auto *controls = visibleControl(view->contentItem(),"readerControls");
        QVERIFY(controls);
        click("readerAppearance");
        QCOMPARE(controls->property("panel").toString(),"appearance");
        const auto pop = visibleControl(controls,"readerPopover");
        QVERIFY(pop);
        // Wait for the Column to position the newly visible buttons.
        QTRY_VERIFY(pop->height() >= 3*31+24);
        click("readerAddNote");
        QCOMPARE(controls->property("panel").toString(),"note");
        auto *editor = visibleControl(controls,"readerNoteText");
        QVERIFY(editor && editor->setProperty("text","Watch the water"));
        QVERIFY(resizeWindow(view,{540,690}));
        QTRY_VERIFY(doc->available() && doc->position()>largePage);
        QCOMPARE(doc->location(),location);
        QCOMPARE(controls->property("notePage").toInt(),doc->position());
        click("readerSaveNote");
        QCOMPARE(doc->marks().size(),2);
        QCOMPARE(doc->marks().last().toMap()["location"].toString(),location);
        QCOMPARE(doc->marks().first().toMap()["page"].toInt(),doc->position());
        doc->search(term);
        QTRY_COMPARE(hits.size(),1);
        QCOMPARE(hits.takeFirst().first().toList().value(0).toMap()["page"].toInt(),doc->position());
        doc->jump(1);
        QTRY_VERIFY(doc->available() && doc->position()==1);
        doc->jump(doc->marks().first().toMap()["page"].toInt(),location);
        QTRY_VERIFY(doc->available() && doc->location()==location);
        view->setProperty("textSize",23);
        QTRY_VERIFY(doc->available());
    }

    void passageResume()
    {
        auto *doc = view->findChild<ReaderDocument *>();
        QVERIFY(doc && doc->location().contains(":Lantern227"));
        QCOMPARE(view->property("textSize").toInt(),23);
        QCOMPARE(doc->marks().size(),2);
        QCOMPARE(doc->marks().last().toMap()["label"].toString(),"Watch the water");
        QCOMPARE(doc->marks().last().toMap()["page"].toInt(),doc->position());
        QCOMPARE(doc->marks().first().toMap()["location"].toString(),doc->location());
        QSignalSpy hits(doc,&ReaderDocument::found);
        doc->search("Lantern 2-27");
        QTRY_COMPARE(hits.size(),1);
        QCOMPARE(hits.takeFirst().first().toList().value(0).toMap()["page"].toInt(),doc->position());
        const auto location = doc->location();
        const QSize opening(view->width(),view->property("viewportHeight").toInt());
        QVERIFY(resizeWindow(view,{540,690}));
        QTRY_COMPARE(view->property("columns").toInt(),1);
        QTest::qWait(100);
        QTRY_VERIFY(doc->available());
        const auto cover = view->property("coverRect").toRect();
        const auto inner = cover.topLeft()+QPoint(cover.width()/4,cover.height()/2);
        QTest::mouseClick(view,Qt::LeftButton,{},inner);
        QVERIFY(!control("readerAppearance"));
        QTest::mouseClick(view,Qt::LeftButton,{},inner);
        QVERIFY(control("readerAppearance"));
        openMenu(cover.center());
        QTest::mouseClick(view,Qt::LeftButton,{},cover.topLeft()+QPoint(30,100));
        QTRY_VERIFY(!control("readerFullscreen"));
        QVERIFY(control("readerAppearance"));
        openMenu(cover.topLeft()+QPoint(32,80));
        click("readerResetWindow");
        QTRY_COMPARE(view->width(),opening.width());
        QTRY_COMPARE(view->property("viewportHeight").toInt(),opening.height());
        QTest::qWait(120);
        QTRY_VERIFY(doc->available());
        QCOMPARE(view->property("coverRect").toRect(),view->mask().boundingRect());
        QCOMPARE(view->property("textSize").toInt(),23);
        QCOMPARE(doc->location(),location);
        click("readerAppearance");
        QTRY_VERIFY(control("readerPopover") && control("readerPopover")->height() > 130);
        click("readerTheme1");
        click("readerResetText");
        QVERIFY(view->property("automaticTextSize").toBool());
        QCOMPARE(control("readerResetText")->property("text").toString(),view->property("textSize").toString()+" pt");
        QVERIFY(control("readerDefaultSize"));
        QCOMPARE(view->property("theme").toInt(),1);
        QTRY_VERIFY(doc->available());
        QCOMPARE(doc->location(),location);
    }

    void automaticSize()
    {
        QVERIFY(view->property("automaticTextSize").toBool());
        QCOMPARE(view->property("theme").toInt(),1);
        int size = 0;
        QVERIFY(QMetaObject::invokeMethod(view,"initialFont",Q_RETURN_ARG(int,size)));
        QCOMPARE(view->property("textSize").toInt(),size);
        view->setProperty("theme",2);
        openMenu(view->property("coverRect").toRect().center());
        QTest::qWait(70);
        QVERIFY(view->grabWindow().save("reader-menu-night.png"));
        click("readerToggleControls");
        QVERIFY(!control("readerAppearance"));
        QTest::mouseClick(view,Qt::LeftButton,{},view->property("coverRect").toRect().center());
        click("readerAppearance");
        QTRY_VERIFY(control("readerPopover") && control("readerPopover")->height() >= 180);
        click("readerTheme5");
        QCOMPARE(view->property("theme").toInt(),5);
    }

    void themeResume()
    {
        QCOMPARE(view->property("theme").toInt(),5);
        click("readerAppearance");
        QTRY_VERIFY(control("readerTheme5"));
        QCOMPARE(control("readerTheme5")->property("text").toString(),"Slate");
        QVERIFY(control("readerTheme5")->property("highlighted").toBool());
        QVERIFY(control("readerControls")->property("night").toBool());
    }

    void movedBook()
    {
        QCOMPARE(first(),3);
        QCOMPARE(view->findChild<QObject *>("readerDocument")->property("marks").toList().size(),1);
    }

    void cleanupTestCase()
    {
        if (view && view->isVisible()) QVERIFY(view->close());
        QVERIFY(warnings.isEmpty());
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    app.setDesktopFileName("library");
    app.styleHints()->setWheelScrollLines(3);
    QCoreApplication::setOrganizationName("LibraryTests");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    if (argc == 5 && QByteArrayView(argv[1]) == "--reader-test") {
        app.setDesktopFileName("library-reader");
        ReaderTest reader;
        reader.qml = app.arguments().at(2);
        reader.book = QJsonDocument::fromJson(argv[4]).object().toVariantMap();
        const int status = QTest::qExec(&reader,QStringList{app.arguments().first(),app.arguments().at(3)});
        // Exercise production shutdown, including the aboutToQuit state
        // drain. qExec by itself never enters the application event loop.
        QTimer::singleShot(0,&app,&QCoreApplication::quit);
        app.exec();
        return status;
    }
    if (argc == 3 && QByteArrayView(argv[1]) == "--managed-reader") {
        // Close independently after the parent hides the shelf.
        app.setDesktopFileName("library-reader");
        QQmlApplicationEngine engine;
        engine.setInitialProperties(QJsonDocument::fromJson(argv[2]).object().toVariantMap());
        engine.load(QUrl::fromLocalFile(qEnvironmentVariable("LIBRARY_TEST_QML")));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        if (!window) return 1;
        ReaderSessions::attach(window);
        QTimer poll;
        QObject::connect(&poll,&QTimer::timeout,window,[&] {
            if (!window->property("failure").toString().isEmpty()) return app.exit(2);
            if (!window->property("ready").toBool()) return;
            poll.stop();
            QTimer::singleShot(500,window,&QQuickWindow::close);
        });
        poll.start(20);
        QTimer::singleShot(10000,&app,[&] { app.exit(3); });
        return app.exec();
    }
    if (argc < 2)
        return 1;
    ShelfTest test;
    test.qml = QString::fromLocal8Bit(argv[1]);
    argv[1] = argv[0];
    return QTest::qExec(&test, argc-1, argv+1);
}

#include "main.moc"
