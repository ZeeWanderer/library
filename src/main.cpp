#include "shelf.h"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSettings>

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
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");
    QGuiApplication app(argc, argv);
    app.setOrganizationName("library");
    app.setApplicationName("library");
    app.setApplicationDisplayName("Library");
    app.setDesktopFileName("library");
    if (!qEnvironmentVariableIsSet("QSG_RHI_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);

    auto *covers = new Covers;
    Shelf shelf(covers);
    QQmlApplicationEngine engine;
    engine.addImageProvider("covers", covers);
    engine.setInitialProperties({{"shelf",QVariant::fromValue(&shelf)}});
    engine.loadFromModule("Library.App", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    const QString path = app.arguments().size() > 1
        ? QDir(app.arguments().at(1)).absolutePath() : QSettings().value("lastLibrary").toString();
    if (!path.isEmpty())
        shelf.open(QUrl::fromLocalFile(path));
    return app.exec();
}
