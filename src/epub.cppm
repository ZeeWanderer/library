module;

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QStringView>

export module library.epub;

export struct Publication {
    QString title, author, locator, timestamp, isbn;
    QByteArray cover;
    QStringList spine;
    QStringList spineIds;
    QList<int> calibreOrder; // zero-based package indexes, linear documents first
    bool rightToLeft = false;
    bool fixedLayout = false;
    bool singlePages = false;
    bool legacyProgress = false;
};

export QString normalizedIsbn(const QString &value);
export Publication calibreAnnotations(const QByteArray &json);
export Publication readEpub(const QString &path, bool withCover = false, bool withSpine = false);

// Resolve a simple Calibre text CFI to context on both sides of the cursor.
// UTF-16 offsets are counted before normalizing spaces. Unsupported range,
// media and escaped forms stay intact in the catalog rather than being guessed.
export struct TextAnchor {
    QString before, after;
    int section = 0; // one-based spine item
    int offset = -1; // normalized text within that item
    double vertical = 0; // percent through an image-only section
    bool singleImage = false; // element coordinates are local to one illustration
    static TextAnchor at(QStringView text, int section, int offset);
    int resolve(QStringView text) const;
};

export QString readingText(QStringView source);
export TextAnchor epubAnchor(const QString &path, const Publication &book, QString cfi);
// Replace only an existing Calibre point on a private staged copy.
export bool updateEpubPosition(const QString &copy, const TextAnchor &point, const QString &timestamp);

// A plan is bound to the source digest by the catalog. Only operate on a
// disposable copy until the ZIP, package and selected artwork verify.
export struct EpubCover {
    QString package, member, format, reason;
    QByteArray updatedPackage;
    bool add = false;
};
export EpubCover planEpubCover(const QString &path, const QString &format);
export void writeEpubCover(const QString &copy, const EpubCover &plan, const QByteArray &bytes);

// Inspect central-directory records without expanding every illustration.
export QJsonObject epubInventory(const QString &path);
