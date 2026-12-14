#include "readerlaunch.h"
#include "shelf.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <csignal>
#include <cstdio>
#include <unistd.h>

ReaderSessions::ReaderSessions(Shelf *shelf) : shelf(shelf)
{
    connect(shelf,&Shelf::readerRequested,this,&ReaderSessions::launch);
}

void ReaderSessions::launch(QString id, QString path, QString title, QString author,
                            QString root, QString libraryId)
{
    const auto key = libraryId + "/" + id;
    if (auto *existing = processes.value(key)) {
        existing->write("A");
        return;
    }
    // Use inherited pipes instead of a public service. Only one argument
    // carries the properties, so book metadata never becomes Qt options.
    const QJsonObject book{{"path",path},{"fileId",id},{"bookTitle",title},
                           {"author",author},{"libraryRoot",root},{"libraryId",libraryId}};
    auto *child = new QProcess(this);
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
    auto *input = new QSocketNotifier(STDIN_FILENO,QSocketNotifier::Read,window);
    connect(input,&QSocketNotifier::activated,window,[input,window] {
        char command;
        if (::read(STDIN_FILENO,&command,1) != 1) {
            input->setEnabled(false);
            return;
        }
        if (command == 'A') {
            if (window->visibility() == QWindow::Minimized) window->showNormal();
            window->requestActivate();
        }
    });
}

#include "readerlaunch.moc"
