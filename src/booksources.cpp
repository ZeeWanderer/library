module;

#include <QCache>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <stop_token>

module library.booksources;
import library.coverimage;

namespace {
int pageSize(const QString &provider) { return provider == "covers" ? 50 : 6; }
using Object = QJsonObject;
using Array = QJsonArray;

[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }

bool allowed(const QUrl &url, bool image)
{
    const auto host = url.host();
    if (url.scheme() != "https" || !url.userInfo().isEmpty() || url.port(443) != 443)
        return false;
    return image ? host == "covers.openlibrary.org" || host == "archive.org" || host.endsWith(".archive.org")
                 : host == "openlibrary.org" || host == "api.crossref.org";
}

// No credentials, cookies, disk cache or arbitrary caller-specified URLs.
// Share a short-lived, size-bounded cache and pace requests across windows.
QByteArray fetch(QUrl url, std::stop_token stop, bool image = false)
{
    struct Cached { QByteArray body; QElapsedTimer age; };
    static QCache<QUrl,Cached> cache(32 * 1024 * 1024);
    static std::mutex mutex;
    static std::condition_variable_any pacing;
    static QElapsedTimer last;
    const auto key = url;
    std::unique_lock lock(mutex);
    for (;;) {
        if (stop.stop_requested()) fail("Lookup cancelled.");
        if (auto *entry = cache.object(key); entry && entry->age.elapsed() < 600000)
            return entry->body;
        const auto delay = last.isValid() ? 1050 - last.elapsed() : 0;
        if (delay <= 0) break;
        // Release the cache lock while pacing. An abandoned selection
        // must not spend a provider request or delay a cache hit.
        pacing.wait_for(lock,stop,std::chrono::milliseconds(delay),[] { return false; });
    }
    last.start();
    lock.unlock();

    QNetworkAccessManager manager;
    const int max = image ? CoverImage::maxBytes : 2 * 1024 * 1024;
    QElapsedTimer elapsed;
    elapsed.start();
    for (int redirects = 0; redirects <= 4; ++redirects) {
        if (stop.stop_requested()) fail("Lookup cancelled.");
        if (!allowed(url,image)) fail("Unexpected provider redirect.");
        QNetworkRequest request(url);
        request.setRawHeader("User-Agent","Library/0.1 (personal desktop catalog)");
        request.setRawHeader("Accept",image ? "image/jpeg, image/png" : "application/json");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
        auto *reply = manager.get(request);
        const std::stop_callback cancel(stop,[reply] {
            QMetaObject::invokeMethod(reply,[reply] {
                if (reply->isRunning()) reply->abort();
            },Qt::QueuedConnection);
        });
        reply->setReadBufferSize(128 * 1024);
        QEventLoop loop;
        QByteArray body;
        QObject::connect(reply,&QNetworkReply::readyRead,&loop,[&] {
            body += reply->readAll();
            if (body.size() > max) reply->abort();
        });
        QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
        QTimer::singleShot(std::max(1,12000 - int(elapsed.elapsed())),&loop,&QEventLoop::quit);
        if (!reply->isFinished()) loop.exec();
        if (stop.stop_requested()) fail("Lookup cancelled.");
        if (body.size() > max) fail("Provider response is too large.");
        if (!reply->isFinished()) {
            reply->abort();
            fail("The provider timed out. Try again later.");
        }
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 429) fail("Provider rate limit reached. Try again later.");
        if (status == 404) fail("No matching record or cover was found.");
        if (reply->error() != QNetworkReply::NoError) fail("Lookup failed. " + reply->errorString());
        if (status >= 300 && status < 400) {
            url = url.resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
            continue;
        }
        body += reply->readAll();
        if (status != 200 || body.isEmpty() || body.size() > max) fail("Invalid provider response.");
        lock.lock();
        auto *entry = new Cached{body,{}};
        entry->age.start();
        cache.insert(key,entry,body.size());
        return body;
    }
    fail("Too many redirects from the provider.");
}

QString first(const QJsonValue &field)
{
    return field.toArray().at(0).toString().simplified().left(512);
}

void add(Object &item, const QString &name, const QString &value)
{
    if (!value.isEmpty()) item[name] = value.simplified().left(512);
}

QString identifier(const QString &key, QChar suffix)
{
    const auto id = key.section('/',-1);
    static const QRegularExpression pattern("^OL[0-9]{1,15}[WM]$");
    return id.endsWith(suffix) && pattern.match(id).hasMatch() ? id : QString();
}
}

QJsonObject BookSources::parse(const QString &provider, const Object &document, int offset)
{
    const bool gallery = provider == "covers";
    const bool editions = gallery || provider == "editions";
    QSet<int> seen;
    const bool crossref = provider == "crossref";
    const auto data = crossref ? document["message"].toObject() : document;
    const auto results = data[crossref ? "items" : editions ? "entries" : "docs"];
    if (!results.isArray()) fail("Unrecognized book provider response.");
    const auto total = data[crossref ? "total-results" : editions ? "size" : "numFound"].toInteger();
    Array items;
    int scanned = 0;
    for (const auto &value : results.toArray()) {
        if (scanned >= pageSize(provider)) break;
        ++scanned;
        const auto row = value.toObject();
        Object hit;
        if (crossref) {
            add(hit,"title",first(row["title"]));
            QStringList authors;
            for (const QJsonValue person : row["author"].toArray()) {
                authors << (person["given"].toString() + " " + person["family"].toString()).simplified();
                if (authors.size() >= 4) break;
            }
            add(hit,"author",authors.join(", "));
            const auto date = row["published"]["date-parts"][0].toArray();
            QStringList parts;
            for (const auto &n : date) parts << QString::number(n.toInt()).rightJustified(2,'0');
            add(hit,"published",parts.join('-'));
            add(hit,"isbn",first(row["ISBN"]));
            add(hit,"publisher",row["publisher"].toString());
            const auto doi = row["DOI"].toString();
            if (doi.startsWith("10.")) hit["url"] = "https://doi.org/" + doi.left(256);
        } else {
            const auto id = identifier(row["key"].toString(),editions ? 'M' : 'W');
            if (id.isEmpty()) continue;
            hit[editions ? "edition" : "work"] = id;
            hit["url"] = (editions ? "https://openlibrary.org/books/" : "https://openlibrary.org/works/") + id;
            add(hit,"title",row["title"].toString());
            if (editions) {
                add(hit,"work",identifier(row["works"][0]["key"].toString(),'W'));
                add(hit,"isbn",first(row["isbn_13"]).isEmpty() ? first(row["isbn_10"]) : first(row["isbn_13"]));
                add(hit,"published",row["publish_date"].toString());
                add(hit,"publisher",first(row["publishers"]));
                add(hit,"language",row["languages"][0]["key"].toString().section('/',-1));
                if (!hit.contains("title")) continue;
                for (const auto &image : row["covers"].toArray()) {
                    const int cover = image.toInt();
                    if (cover <= 0 || (gallery && seen.contains(cover))) continue;
                    hit["cover_id"] = cover;
                    if (!gallery) break;
                    seen.insert(cover);
                    items.append(hit);
                }
                if (gallery) continue;
            } else {
                if (row["cover_i"].toInt() > 0) hit["cover_id"] = row["cover_i"];
                add(hit,"author",row["author_name"].toVariant().toStringList().mid(0,4).join(", "));
                if (row["first_publish_year"].toInt()) hit["first_year"] = row["first_publish_year"];
            }
        }
        if (hit.contains("title")) items.append(hit);
    }
    return {{"provider",provider},{"items",items},{"total",total},
            {"page_size",pageSize(provider)},
            {"next_offset",offset + pageSize(provider) < total && scanned
                ? QJsonValue(offset + pageSize(provider)) : QJsonValue(QJsonValue::Null)}};
}

QJsonObject BookSources::search(const QString &provider, const QString &query, int offset, std::stop_token stop)
{
    const QString term = query.simplified();
    if (term.isEmpty() || term.size() > 256 || offset < 0 || offset > 9990)
        fail("Use a search term of 1 to 256 characters and a valid offset.");
    QUrl url;
    QUrlQuery params;
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(term));
    if (provider == "openlibrary" && identifier(term,'M') == term) {
        const auto record = QJsonDocument::fromJson(fetch(
            QUrl("https://openlibrary.org/books/" + term + ".json"),stop)).object();
        auto page = parse("editions",{{"entries",Array{record}},{"size",1}},0);
        page["provider"] = provider;
        return page;
    }
    if (provider == "openlibrary") {
        url = QUrl("https://openlibrary.org/search.json");
        params.addQueryItem("q",encoded);
        params.addQueryItem("fields","key,title,author_name,cover_i,first_publish_year");
    } else if (provider == "editions" || provider == "covers") {
        if (identifier(term,'W') != term) fail("Use an Open Library work ID such as OL59800W.");
        url = QUrl("https://openlibrary.org/works/" + term + "/editions.json");
    } else if (provider == "crossref") {
        url = QUrl("https://api.crossref.org/works");
        params.addQueryItem("query.bibliographic",encoded);
        params.addQueryItem("filter","type:book,type:monograph,type:edited-book");
        params.addQueryItem("select","DOI,title,author,ISBN,publisher,published");
    } else {
        fail("Unknown metadata provider.");
    }
    params.addQueryItem(provider == "crossref" ? "rows" : "limit",QString::number(pageSize(provider)));
    params.addQueryItem("offset",QString::number(offset));
    url.setQuery(params);
    return parse(provider,QJsonDocument::fromJson(fetch(url,stop)).object(),offset);
}

CoverImage BookSources::cover(int id, std::stop_token stop)
{
    if (id <= 0) fail("Choose a positive Open Library cover ID.");
    const auto key = QString::number(id);
    return CoverImage::decode(fetch(QUrl("https://covers.openlibrary.org/b/id/" + key + "-L.jpg?default=false"),stop,true),
                              "openlibrary:" + key);
}
