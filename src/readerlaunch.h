#pragma once

#include <QHash>
#include <QObject>
#include <QString>

class Shelf;
class QProcess;
class QQuickWindow;

// One process per open book. A reader owns its Qt Quick render thread and
// Vulkan device, so neither creating nor destroying it can stop the shelf.
class ReaderSessions final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool empty READ empty NOTIFY changed)
public:
    explicit ReaderSessions(Shelf *shelf);
    bool empty() const { return processes.isEmpty(); }
    static void attach(QQuickWindow *window);
signals:
    void changed();
private:
    void launch(QString id, QString path, QString title, QString author, QString root, QString libraryId,
                const QString &token);
    QHash<QString,QProcess *> processes;
    Shelf *shelf;
};
