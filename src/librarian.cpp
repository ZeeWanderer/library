module;

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSaveFile>
#include <stdexcept>
#ifdef Q_OS_UNIX
#include <sys/file.h>
#endif

module library.catalog;

namespace {
QByteArray digest(const QByteArray &body)
{
    return QCryptographicHash::hash(body,QCryptographicHash::Sha256).toHex();
}

QByteArray json(const QJsonObject &obj) { return QJsonDocument(obj).toJson(QJsonDocument::Compact); }

QByteArray readFile(const QString &name)
{
    QFileInfo info(name);
    if (!info.exists() && !info.isSymLink()) return {};
    QFile file(name);
    if (!info.isFile() || info.isSymLink() || info.size() > 8*1024*1024 || !file.open(QIODevice::ReadOnly))
        throw std::runtime_error("Cannot safely read existing librarian instructions.");
    const auto bytes = file.readAll();
    if (file.error() != QFile::NoError) throw std::runtime_error("Cannot read librarian instructions.");
    return bytes;
}

void replace(const QString &path, const QByteArray &previous, const QByteArray &next)
{
    if (previous == next) return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(next) != next.size() || readFile(path) != previous || !file.commit())
        throw std::runtime_error("Librarian instructions changed or could not be saved.");
}

QDir subdir(QDir base, const QString &name)
{
    const auto path = base.filePath(name);
    if (QFileInfo(path).isSymLink() || (!base.exists(name) && !base.mkdir(name)) ||
        !base.cd(name) || base.canonicalPath() != path)
        throw std::runtime_error("Cannot safely access the library knowledge folder.");
    return base;
}

void refreshGuide(const QDir &root, const QString &libraryId, const QJsonArray &stock)
{
    const auto path = root.filePath("AGENTS.md");
    if (QFileInfo(path).isSymLink()) return;
    const auto before = readFile(path);
    const auto header = [](const QByteArray &body) {
        return "<!-- Library generated SHA256 " + digest(body) + " -->\n";
    };
    const auto split = before.indexOf('\n') + 1;
    if (QFileInfo::exists(path) && (!split || before.left(split) != header(before.mid(split)))) return;
    QByteArray body = "# Library\n\nRead `AGENTS.local.md` here if present. Keep owner-specific guidance there. "
        "Library updates this file only while unmodified. When Apollo is available, consult this directory's "
        "`agent-workflow` records for local refinements and save durable decisions there.\n\n"
        "This library has ID `" + libraryId.toUtf8() + "`.\n";
    for (const auto &value : stock) {
        const auto record = value.toObject();
        body += "\n## " + record["title"].toString().toUtf8() + "\n\n" + record["body"].toString().toUtf8() + "\n";
    }
    replace(path,before,header(body) + body);
}
}

void Catalog::refreshInstructions() const
{
    checkIdentity();
    const auto stock = QJsonDocument::fromJson(readFile(":/librarian/defaults.json")).array();
    if (stock.isEmpty()) throw std::runtime_error("Missing librarian guidance.");
    QMap<QString,QJsonObject> defaults;
    for (const auto &value : stock) {
        auto record = value.toObject();
        record["tags"] = QJsonArray{"agent-workflow"};
        record["links"] = QJsonArray{};
        record["status"] = "current";
        defaults.insert(record["id"].toString(),record);
    }
    refreshGuide(root,libraryId,stock);

    // Coordinate with the Apollo v6 writer. Never upgrade a foreign store.
    const auto context = subdir(root,".context");
    const auto records = subdir(context,"records");
    const auto marker = records.filePath("format.json");
    const QByteArray format = "{\"dotcontext\":6}";
    const auto state = subdir(subdir(subdir(context,".state"),"apollo"),"memory");
    QFile guard(state.filePath("lock"));
    if (QFileInfo(guard).isSymLink() || !guard.open(QIODevice::ReadWrite)) return;
#ifdef Q_OS_UNIX
    if (::flock(guard.handle(), LOCK_EX | LOCK_NB)) return;
#endif
    if (!QFileInfo::exists(marker)) {
        if (!records.entryList(QDir::Files | QDir::Hidden).isEmpty()) return;
        replace(marker,{},format);
    }
    if (QJsonDocument::fromJson(readFile(marker)).object() != QJsonObject{{"dotcontext",6}}) return;
    const auto attributes = records.filePath(".gitattributes");
    if (!QFileInfo::exists(attributes)) replace(attributes,{},"/*.jsonl merge=apollo\n");
    const auto shard = records.filePath("librarian.jsonl");
    const auto manifest = context.filePath("library-defaults.json");
    const auto previous = readFile(shard);
    const auto baseline = readFile(manifest);
    auto hashes = QJsonDocument::fromJson(baseline).object();
    if (QFileInfo::exists(manifest) && hashes.isEmpty()) return;
    QMap<QString,QByteArray> lines;
    for (const auto &line : previous.split('\n')) {
        if (line.trimmed().isEmpty()) continue;
        const auto id = QJsonDocument::fromJson(line).object()["id"].toString();
        if (!id.startsWith("librarian:") || lines.contains(id)) return;
        lines.insert(id,line);
    }
    // Store the previous stock digest per ID. A deleted default stays
    // deleted. A local addition, override or supersession stays local.
    bool changed = false;
    for (auto [id,record] : defaults.asKeyValueRange()) {
        const auto next = json(record);
        if (lines.contains(id)) {
            const auto current = json(QJsonDocument::fromJson(lines[id]).object());
            if (current != next && hashes.value(id).toString() != QString::fromLatin1(digest(current))) continue;
            if (current != next) changed = true;
        } else {
            if (hashes.contains(id)) continue;
            changed = true;
        }
        lines[id] = next;
        hashes[id] = QString::fromLatin1(digest(next));
    }
    if (changed) replace(shard,previous,lines.values().join('\n') + '\n');
    if (!hashes.isEmpty()) replace(manifest,baseline,json(hashes));
}
