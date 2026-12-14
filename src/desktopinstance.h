#pragma once

#include <QObject>
#include <QPointer>
#include <functional>

class QWindow;
class Shelf;

// One shelf and one reader per physical path in this Wayland session.
// Claim the name before constructing QML or starting any catalog work.
class DesktopInstance final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.library.Window")
public:
    enum class Start { Primary, Forwarded, Failed };
    ~DesktopInstance() override;
    Start start(const QString &book, const QString &directory = {});
    void attach(QWindow *window, Shelf *shelf = nullptr);
    Q_INVOKABLE bool claimSelection(const QString &file);
    static void activateBook(const QString &path, const QString &token);
    static void withToken(QObject *context, std::function<void(QString)> ready);

public slots:
    Q_SCRIPTABLE void Activate(const QString &token, const QString &directory);
private:
    void openRequested();
    QPointer<QWindow> window;
    Shelf *shelf = nullptr;
    QString service, pendingDirectory;
};
