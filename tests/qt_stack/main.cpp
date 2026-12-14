#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimer>

#include <memory>
#include <zip.h>

static bool checkZip(const char *path)
{
    std::unique_ptr<zip_t, decltype(&zip_discard)> archive(
        zip_open(path, ZIP_RDONLY, nullptr), zip_discard);
    if (!archive)
        return false;

    std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(
        zip_fopen(archive.get(), "META-INF/calibre_bookmarks.txt", 0), zip_fclose);
    constexpr QByteArrayView expected("encoding=json+base64:W10=");
    char buffer[expected.size() + 1];
    return file && zip_fread(file.get(), buffer, sizeof(buffer)) == expected.size()
        && QByteArrayView(buffer, expected.size()) == expected;
}

static int fail(const QString &reason)
{
    qCritical().noquote() << reason;
    return 1;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc != 2 || !checkZip(argv[1]))
        return fail("Cannot read the ZIP fixture");

    auto sql = QSqlDatabase::addDatabase("QSQLITE");
    sql.setDatabaseName(":memory:");
    if (!sql.open())
        return fail(sql.lastError().text());
    QSqlQuery query(sql);
    if (!query.exec("SELECT sqlite_version()") || !query.next())
        return fail(query.lastError().text());
    qInfo().noquote() << "Qt" << qVersion() << app.platformName()
                      << "libzip" << zip_libzip_version() << "SQLite" << query.value(0).toString();

    // This test deliberately requires Vulkan on Linux to catch silent fallback.
#ifdef Q_OS_LINUX
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
#endif
    QQmlApplicationEngine engine;
    engine.loadFromModule("Library.Probe", "Probe");
    if (engine.rootObjects().isEmpty())
        return fail("Cannot load QML probe");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
    if (!window)
        return fail("Expected a Qt Quick window");

    QObject::connect(window, &QQuickWindow::sceneGraphError, &app,
                     [&](auto, const QString &reason) { app.exit(fail(reason)); });
    QObject::connect(window, &QQuickWindow::frameSwapped, &app, [&] {
#ifdef Q_OS_LINUX
        if (window->rendererInterface()->graphicsApi() != QSGRendererInterface::Vulkan)
            return app.exit(fail("Expected the Vulkan scene graph backend"));
#endif
        const QImage frame = window->grabWindow();
        if (frame.isNull())
            return app.exit(fail("Cannot read the rendered frame"));
        const auto pixel = [&](int x, int y) {
            const auto scale = frame.devicePixelRatio();
            return frame.pixelColor(qRound(x * scale), qRound(y * scale)).name();
        };
        if (pixel(16, 16) != "#38b27c" || pixel(4, 4) != "#493426")
            return app.exit(fail("Rendered pixels differ from the QML fixture"));
        qInfo() << "Frame verified" << frame.size();
        app.exit(0);
    }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    QTimer::singleShot(7000, &app, [&] { app.exit(fail("No frame presented")); });
    window->show();
    return app.exec();
}
