#include "booklookup.h"
#include "booksources.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

void BookLookup::cancel()
{
    ++serial;
    running = false;
    message.clear();
    candidate = {};
    emit changed();
}

void BookLookup::clear()
{
    cancel();
    draft = {};
}

void BookLookup::run(std::function<Reply()> job, bool local)
{
    message.clear();
    running = true;
    candidate = {};
    emit changed();
    auto *watcher = new QFutureWatcher<Reply>(this);
    connect(watcher,&QFutureWatcher<Reply>::finished,this,[this,watcher,ticket = ++serial,local] {
        watcher->deleteLater();
        if (ticket != serial) return;
        const auto reply = watcher->result();
        running = false;
        message = reply.error;
        emit changed();
        if (!message.isEmpty()) return;
        if (!reply.page.isEmpty()) {
            emit results(reply.page);
            return;
        }
        candidate = reply.image;
        if (local) choose();
        emit artwork(candidate.key(),"data:image/png;base64," + QString::fromLatin1(candidate.thumbnail().toBase64()),local);
    });
    watcher->setFuture(QtConcurrent::run([job = std::move(job)] {
        try { return job(); }
        catch (const std::exception &error) { return Reply{{},{},QString::fromUtf8(error.what())}; }
    }));
}

void BookLookup::local(const QUrl &file)
{
    run([file] { return Reply{{},CoverImage::fromFile(file.toLocalFile()),{}}; },true);
}

void BookLookup::preview(int id)
{
    run([id] { return Reply{{},BookSources::cover(id),{}}; });
}

void BookLookup::search(const QString &provider, const QString &query, int offset)
{
    run([=] { return Reply{BookSources::search(provider,query,offset).toVariantMap(),{},{}}; });
}
