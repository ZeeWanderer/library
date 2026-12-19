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

// Keep backing buffers alive until libzip finishes consuming every member.
inline void writeEpub(const QString &path, const QList<QPair<QByteArray,QByteArray>> &entries)
{
    auto *archive = zip_open(QFile::encodeName(path), ZIP_CREATE | ZIP_EXCL, nullptr);
    QVERIFY(archive);
    for (const auto &[name,data] : entries) {
        auto *source = zip_source_buffer(archive,data.data(),data.size(),0);
        QVERIFY(source);
        const auto index = zip_file_add(archive,name,source,0);
        QVERIFY(index >= 0);
        if (index == 0) QCOMPARE(zip_set_file_compression(archive,index,ZIP_CM_STORE,0),0);
    }
    QCOMPARE(zip_close(archive),0);
}

inline void writeChapters(const QString &path, const QList<QByteArray> &bodies,
                          int nonLinear = 0, const QByteArray &png = {}, const QByteArray &cfi = {},
                          const QByteArray &head = {})
{
    QList<QPair<QByteArray,QByteArray>> entries{
        {"mimetype","application/epub+zip"},
        {"META-INF/container.xml","<container version='1.0' xmlns='urn:oasis:names:tc:opendocument:xmlns:container'>"
         "<rootfiles><rootfile full-path='book.opf' media-type='application/oebps-package+xml'/></rootfiles></container>"}};
    QByteArray manifest, spine;
    for (int i = 0; i < bodies.size(); ++i) {
        const auto id = "c" + QByteArray::number(i+1);
        const auto name = id + ".xhtml";
        manifest += "<item id='" + id + "' href='" + name + "' media-type='application/xhtml+xml'/>";
        spine += "<itemref idref='" + id + (nonLinear == i+1 ? "' linear='no'/>" : "'/>");
        entries.append({name,"<?xml version='1.0' encoding='UTF-8'?>"
            "<html xmlns='http://www.w3.org/1999/xhtml'><head><title>Test</title>" + head + "</head><body>"
            + bodies.at(i) + "</body></html>"});
    }
    if (!png.isEmpty()) {
        manifest += "<item id='plate' href='plate.png' media-type='image/png'/>";
        entries.append({"plate.png",png});
    }
    if (!cfi.isEmpty()) {
        const auto mark = R"([{"type":"last-read","pos_type":"epubcfi","pos":")" + cfi
                        + R"(","timestamp":"2023-01-01T00:00:00Z"}])";
        entries.append({"META-INF/calibre_bookmarks.txt","encoding=json+base64:\n" + mark.toBase64()});
    }
    entries.append({"book.opf","<package version='3.0' unique-identifier='id' xmlns='http://www.idpf.org/2007/opf'>"
        "<metadata xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:identifier id='id'>test</dc:identifier>"
        "<dc:title>Test</dc:title><dc:language>en</dc:language></metadata><manifest>"
        + manifest + "</manifest><spine>" + spine + "</spine></package>"});
    writeEpub(path,entries);
}

inline void writeNovel(const QString &path, bool rtl = false, int chapters = 5, int paragraphs = 0,
                       const QByteArray &annotations = {})
{
    const QByteArray styles = rtl ? "<meta property='rendition:spread'>none</meta>" : "";
    QByteArray opf = "<package xmlns='http://www.idpf.org/2007/opf' version='3.0' unique-identifier='id'>"
                     "<metadata xmlns:dc='http://purl.org/dc/elements/1.1/'>"
                     "<dc:title>The Lantern</dc:title><dc:creator>Elaine Grey</dc:creator>"
                     "<dc:language>en</dc:language><dc:identifier id='id'>lantern</dc:identifier>" + styles +
                     "</metadata><manifest>";
    QByteArray spine = rtl ? "<spine page-progression-direction='rtl'>" : "<spine>";
    QList<QPair<QByteArray,QByteArray>> entries = {
        {"mimetype","application/epub+zip"},
        {"META-INF/container.xml","<container version='1.0' xmlns='urn:oasis:names:tc:opendocument:xmlns:container'>"
         "<rootfiles><rootfile full-path='book.opf' media-type='application/oebps-package+xml'/></rootfiles></container>"}};
    QByteArray nav = "<html xmlns='http://www.w3.org/1999/xhtml' xmlns:epub='http://www.idpf.org/2007/ops'>"
        "<head><title>Contents</title></head><body><nav epub:type='toc'><ol>";
    for (int i = 1; i <= chapters; ++i) {
        const auto number = QByteArray::number(i);
        // Exercise long spine paths when resolving chapter links.
        const auto name = (paragraphs ? QByteArray(100,'a') : QByteArray{}) + number + ".xhtml";
        nav += "<li><a href='" + name + "'>" + (i == chapters ? QByteArray("Index") : "Chapter " + number) + "</a></li>";
        opf += "<item id='c" + number + "' href='" + name + "' media-type='application/xhtml+xml'/>";
        spine += "<itemref idref='c" + number + "'/>";
        QByteArray text =
            "<html xmlns='http://www.w3.org/1999/xhtml'><head><title>The Lantern</title></head><body>"
            "<h2 style='text-align:center'>Chapter " + number + "</h2>"
            "<p>By noon the tide had turned. From the window, Nora could see the little boats draw together "
            "and then turn, one after another, as if they had remembered an appointment somewhere out at sea.</p>"
            "<p>The girl who kept the light had left a letter on the table. The paper was folded twice and "
            "the corner was just beginning to lift in the warm afternoon air.</p>"
            "<p>“If you are reading this,” it began, “you have found the old key. Take it with you when "
            "you cross to the island. The blue door at the end of the garden will be locked.”</p>"
            "<p>The road wound round the bay, passing a church and a row of white cottages. "
            "Beyond the last one she turned aside and walked down to the shore.</p>";
        for (int j = 1; j <= paragraphs; ++j)
            text += "<p>She stood by the door and watched the lanterns on the water. Lantern " +
                    number + "-" + QByteArray::number(j) + " came into view and disappeared.</p>";
        text += "</body></html>";
        entries.append({name,text});
    }
    if (!rtl) {
        opf += "<item id='toc' href='nav.xhtml' media-type='application/xhtml+xml' properties='nav'/>";
        entries.append({"nav.xhtml",nav + "</ol></nav></body></html>"});
    }
    entries.append({"book.opf",opf + "</manifest>" + spine + "</spine></package>"});
    if (!annotations.isEmpty()) {
        entries.append({"META-INF/calibre_bookmarks.txt",annotations});
    } else if (rtl) {
        const QByteArray mark = R"json([{"type":"last-read","pos_type":"epubcfi","pos":"epubcfi(/6/2/4/4/1:21)","timestamp":"2025-01-01T12:30:00Z"}])json";
        entries.append({"META-INF/calibre_bookmarks.txt","encoding=json+base64:\n" + mark.toBase64()});
    }
    writeEpub(path,entries);
}
