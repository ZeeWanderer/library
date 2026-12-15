module;

#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonObject>
#include <QSize>
#include <stdexcept>

module library.coverimage;

CoverImage CoverImage::fromFile(const QString &path)
{
    QFile file(path);
    if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly))
        throw std::runtime_error("Cannot read the selected cover.");
    return decode(file.read(maxBytes + 1),"file");
}

CoverImage CoverImage::decode(QByteArray bytes, const QString &source)
{
    if (bytes.isEmpty() || bytes.size() > maxBytes)
        throw std::runtime_error("Choose a nonempty JPEG or PNG up to 24 MiB.");
    const bool jpeg = bytes.startsWith("\xff\xd8\xff");
    if (!jpeg && !bytes.startsWith("\x89PNG\r\n\x1a\n"))
        throw std::runtime_error("Choose a JPEG or PNG cover.");
    QBuffer input(&bytes);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input, jpeg ? "jpeg" : "png");
    reader.setAutoDetectImageFormat(false);
    reader.setAutoTransform(true);
    const QSize native = reader.size();
    if (native.isEmpty() || qint64(native.width()) * native.height() > 32000000)
        throw std::runtime_error("Choose a readable cover up to 32 megapixels.");
    QImage image = reader.read();
    if (image.isNull())
        throw std::runtime_error("The cover image is damaged or incomplete.");

    CoverImage art;
    art.size = image.size();
    if (image.width() > 360 || image.height() > 486)
        image = image.scaled(360,486,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    QBuffer preview(&art.small);
    preview.open(QIODevice::WriteOnly);
    if (!image.save(&preview,"PNG"))
        throw std::runtime_error("Cannot prepare a preview of this cover.");
    art.original = std::move(bytes);
    art.digest = QString::fromLatin1(QCryptographicHash::hash(art.original,QCryptographicHash::Sha256).toHex());
    art.extension = jpeg ? "jpg" : "png";
    art.origin = source;
    return art;
}

QString CoverImage::path() const
{
    return "attachments/covers/" + digest.left(2) + "/" + digest + "." + extension;
}

CoverImage CoverImage::optimized(int maxEdge, int quality) const
{
    if (maxEdge < 256 || maxEdge > 8192 || quality < 30 || quality > 100)
        throw std::runtime_error("Invalid resize or quality setting.");
    QBuffer input;
    input.setData(original);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input,extension == "jpg" ? "jpeg" : "png");
    reader.setAutoTransform(true);
    QImage image = reader.read();
    if (image.isNull() || image.hasAlphaChannel())
        throw std::runtime_error("Keep the original PNG to preserve transparency.");
    if (image.width() > maxEdge || image.height() > maxEdge)
        image = image.scaled(maxEdge,maxEdge,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    QByteArray compressed;
    QBuffer output(&compressed);
    output.open(QIODevice::WriteOnly);
    if (!image.save(&output,"JPEG",quality))
        throw std::runtime_error("Could not encode the cover.");
    return decode(std::move(compressed),origin);
}

QJsonObject CoverImage::details() const
{
    return {{"sha256",digest},{"source",origin},{"width",size.width()},{"height",size.height()},
            {"bytes",original.size()},{"format",extension}};
}
