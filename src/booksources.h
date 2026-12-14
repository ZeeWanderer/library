#pragma once

#include "coverimage.h"
#include <QUrl>
#include <stop_token>

// Fixed public endpoints. Only caller-supplied search terms, work IDs or
// cover IDs reach the network. Call on a worker or the stdio server thread.
namespace BookSources {
QJsonObject search(const QString &provider, const QString &query, int offset = 0,
                   std::stop_token stop = {});
CoverImage cover(int coverId, std::stop_token stop = {});
QJsonObject parse(const QString &provider, const QJsonObject &document, int offset);
}
