#include "readerlaunch.h"
#include "shelf.h"
#include "desktopinstance.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQuickWindow>
#include <csignal>
#include <cstdio>

ReaderSessions::ReaderSessions(Shelf *shelf) : shelf(shelf)
{
    connect(shelf,&Shelf::readerRequested,this,
        [this](QString id, QString path, QString title, QString author, QString root, QString libraryId) {
            DesktopInstance::withToken(this,[=,this](const QString &token) {
                launch(id,path,title,author,root,libraryId,token);
            });
        });
}

void ReaderSessions::launch(QString id, QString path, QString title, QString author,
                            QString root, QString libraryId, const QString &token)
{
    // Shelf::dispatch already resolved and verified the canonical path.
    const auto key = path;
    if (processes.contains(key)) {
        DesktopInstance::activateBook(path,token);
        return;
    }
    // A single argument carries the properties, so book metadata never
    // becomes Qt options. Only the inherited pipe reports reading readiness.
    const QJsonObject book{{"path",path},{"fileId",id},{"bookTitle",title},
                           {"author",author},{"libraryRoot",root},{"libraryId",libraryId}};
    auto *child = new QProcess(this);
    if (!token.isEmpty()) {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("XDG_ACTIVATION_TOKEN",token);
        child->setProcessEnvironment(environment);
    }
    processes.insert(key,child);
    emit changed();
    child->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    const auto drain = [this,child,root,id,libraryId] {
        while (child->canReadLine()) {
            const auto line = child->readLine();
            if (line == "ready\n" && shelf->root() == root && shelf->identity() == libraryId)
                shelf->markOpened(id);
        }
    };
    connect(child,&QProcess::readyReadStandardOutput,this,drain);
    const auto finish = [this,key,child,drain](bool failed) {
        drain();
        processes.remove(key);
        child->deleteLater();
        if (failed) emit shelf->problem("Library Reader could not open this book.");
        emit changed();
    };
    connect(child,&QProcess::errorOccurred,this,[finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) finish(true);
    });
    connect(child,&QProcess::finished,this,[finish](int code,QProcess::ExitStatus status) {
        finish(code != 0 || status != QProcess::NormalExit);
    });
    child->start(QCoreApplication::applicationFilePath(),
                 {"--managed-reader",QString::fromUtf8(QJsonDocument(book).toJson(QJsonDocument::Compact))});
}

// Child side. EOF just means the launching shelf went away. Never wait for
// an acknowledgement from it, and never let a broken pipe end a reading session.
class ShelfPipe final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
public slots:
    void ready() { std::puts("ready"); std::fflush(stdout); }
};

void ReaderSessions::attach(QQuickWindow *window)
{
    std::signal(SIGPIPE,SIG_IGN);
    auto *pipe = new ShelfPipe(window);
    connect(window,SIGNAL(read()),pipe,SLOT(ready()));
}

#include "readerlaunch.moc"
