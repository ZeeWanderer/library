#pragma once

#include <QFile>
#include <QTest>
#include <zip.h>

inline void writeBook(const QString &path, const QByteArray &art = "art", bool withPosition = true,
                      const QByteArray &identifiers = {})
{
    auto *archive = zip_open(QFile::encodeName(path), ZIP_CREATE | ZIP_EXCL, nullptr);
    QVERIFY(archive);
    auto add = [archive](const char *name, QByteArrayView text) {
        auto *data = zip_source_buffer(archive, text.data(), text.size(), 0);
        QVERIFY(data);
        QVERIFY(zip_file_add(archive, name, data, 0) >= 0);
    };
    add("META-INF/container.xml", "<container><rootfiles><rootfile full-path=\"OEBPS/book.opf\"/></rootfiles></container>");
    const QByteArray opf = "<package xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><metadata>" + identifiers +
        "<dc:title>Сонце</dc:title><dc:creator>A. Author</dc:creator></metadata>"
        "<manifest><item id=\"art\" href=\"art%20cover.png\" media-type=\"image/png\" properties=\"cover-image\"/></manifest></package>";
    add("OEBPS/book.opf", opf);
    add("OEBPS/art cover.png", art);
    if (withPosition)
        add("META-INF/calibre_bookmarks.txt", "encoding=json+base64:W3sidHlwZSI6Imxhc3QtcmVhZCIsInBvc190eXBlIjoiZXB1YmNmaSIsInBvcyI6ImVwdWJjZmkoLzYvNCkiLCJ0aW1lc3RhbXAiOiIyMDI2LTEyLTEzVDEyOjM0OjU2WiJ9XQ==");
    QCOMPARE(zip_close(archive), 0);
}
