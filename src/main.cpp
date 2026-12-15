#include "shelf.h"
#include "desktopinstance.h"
#include "readerlaunch.h"
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSettings>

import library.catalog;
import library.mcp;

int main(int argc, char **argv)
{
    if (argc == 3 && QByteArrayView(argv[1]) == "--refresh-instructions") {
        QCoreApplication app(argc, argv);
        try {
            Catalog(app.arguments().at(2),Catalog::Access::ReadOnly).refreshInstructions();
            return 0;
        } catch (const std::exception &e) {
            qCritical("%s",e.what());
            return 1;
        }
    }
    if (argc > 1 && QByteArrayView(argv[1]) == "--mcp") {
        QCoreApplication app(argc, argv);
        app.setOrganizationName("library");
        app.setApplicationName("library");
        return serveLibrary(app.arguments().mid(2));
    }
    // Inspect argv[0] before Qt resolves the executable symlink.
    const bool readerLauncher = QFileInfo(QString::fromLocal8Bit(argv[0])).fileName() == "library-reader";
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");
    QGuiApplication app(argc, argv);
    app.setOrganizationName("library");
    app.setApplicationName("library");
    const auto args = app.arguments().mid(1);
    const bool managed = args.size() == 2 && args.first() == "--managed-reader";
    const bool explicitReader = args.value(0) == "--reader";
    const auto input = args.value(explicitReader ? 1 : 0);
    const QString path = input.startsWith("file:") ? QUrl(input).toLocalFile() : input;
    const bool reader = readerLauncher || managed || explicitReader ||
        (!path.isEmpty() && QFileInfo(path).isFile());
    app.setApplicationDisplayName(reader ? "Library Reader" : "Library");
    app.setDesktopFileName(reader ? "library-reader" : "library");
    if (!qEnvironmentVariableIsSet("QSG_RHI_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);

    DesktopInstance instance;
    if (reader) {
        QVariantMap properties;
        if (managed) {
            const auto book = QJsonDocument::fromJson(args.last().toUtf8()).object();
            for (auto key : {"path","fileId","bookTitle","author","libraryRoot","libraryId"})
                properties.insert(key,book.value(key).toString());
            if (properties["libraryRoot"].toString().isEmpty() || properties["fileId"].toString().isEmpty()
                || properties["libraryId"].toString().isEmpty() || !QFileInfo(properties["path"].toString()).isAbsolute())
                return 2;
        } else {
            if (args.size() > (explicitReader ? 2 : 1) || (path.isEmpty() && !input.isEmpty())) {
                qWarning("Usage: library-reader [local ebook]");
                return 2;
            }
            if (!path.isEmpty()) properties.insert("path",QFileInfo(path).absoluteFilePath());
        }
        if (properties.contains("path")) {
            const auto start = instance.start(properties.value("path").toString());
            if (start != DesktopInstance::Start::Primary)
                return start == DesktopInstance::Start::Forwarded ? 0 : 1;
        } else {
            properties.insert("instance",QVariant::fromValue(&instance));
        }
        app.setWindowIcon(QIcon(":/resources/icons/library-reader.svg"));
        QQmlApplicationEngine engine;
        engine.setInitialProperties(properties);
        engine.loadFromModule("Library.App","ReaderWindow");
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        if (!window) return 1;
        instance.attach(window);
        if (managed) ReaderSessions::attach(window);
        return app.exec();
    }

    const auto directory = path.isEmpty() ? QString{} : QDir(path).absolutePath();
    const auto start = instance.start({},directory);
    if (start != DesktopInstance::Start::Primary)
        return start == DesktopInstance::Start::Forwarded ? 0 : 1;
    app.setQuitOnLastWindowClosed(false);
    auto *covers = new Covers;
    Shelf shelf(covers);
    ReaderSessions sessions(&shelf);
    QQmlApplicationEngine engine;
    engine.addImageProvider("covers", covers);
    engine.setInitialProperties({{"shelf",QVariant::fromValue(&shelf)},
                                 {"sessions",QVariant::fromValue(&sessions)}});
    engine.loadFromModule("Library.App", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    const QString root = directory.isEmpty() ? QSettings().value("lastLibrary").toString() : directory;
    if (!root.isEmpty()) shelf.open(QUrl::fromLocalFile(root));
    instance.attach(qobject_cast<QQuickWindow *>(engine.rootObjects().first()),&shelf);
    return app.exec();
}
