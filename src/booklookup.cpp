#include "booklookup.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

import library.booksources;

void BookLookup::cancel()
{
    request.request_stop();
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

void BookLookup::run(std::function<Reply(std::stop_token)> job, bool local)
{
    request.request_stop();
    request = std::stop_source{};
    const auto token = request.get_token();
    message.clear();
    running = true;
    candidate = {};
    emit changed();
    auto *watcher = new QFutureWatcher<Reply>(this);
    connect(watcher,&QFutureWatcher<Reply>::finished,this,[this,watcher,token,local] {
        watcher->deleteLater();
        if (token.stop_requested()) return;
        const auto reply = watcher->result();
        running = false;
        message = reply.error;
        emit changed();
        if (token.stop_requested() || !message.isEmpty()) return;
        if (!reply.page.isEmpty()) {
            emit results(reply.page);
            return;
        }
        candidate = reply.image;
        if (local) choose();
        emit artwork(candidate.key(),"data:image/png;base64," + QString::fromLatin1(candidate.thumbnail().toBase64()),local);
    });
    watcher->setFuture(QtConcurrent::run([job = std::move(job),token] {
        if (token.stop_requested()) return Reply{};
        try { return job(token); }
        catch (const std::exception &error) { return Reply{{},{},QString::fromUtf8(error.what())}; }
    }));
}

void BookLookup::local(const QUrl &file)
{
    run([file](std::stop_token) { return Reply{{},CoverImage::fromFile(file.toLocalFile()),{}}; },true);
}

void BookLookup::preview(int id)
{
    run([id](std::stop_token stop) { return Reply{{},BookSources::cover(id,stop),{}}; });
}

void BookLookup::search(const QString &provider, const QString &query, int offset)
{
    run([=](std::stop_token stop) { return Reply{BookSources::search(provider,query,offset,stop).toVariantMap(),{},{}}; });
}
