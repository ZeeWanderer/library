#pragma once

#include <stdint.h>

// Private pipes between same-host binaries. A request contains a layout
// and optionally NUL-terminated UTF-8 spine links. Page numbers are one-based.
enum {
    ReaderProtocol = 0x4c425202,
    ReaderIndex = 1, ReaderSection, ReaderPaint,
    ReaderMaxBytes = 32 * 1024 * 1024,
    ReaderMaxPixels = 4000000, ReaderMaxSide = 4096,
    ReaderMaxPages = 100000, ReaderMaxHeadings = 5000
};

struct ReaderRequest {
    uint32_t version, command;
    int32_t width, height, font, fixed;
    int32_t page, pixelWidth, pixelHeight;
    uint32_t links;
};

// Paint replies contain contiguous premultiplied RGBA. An index begins with
// big-endian count, base, spine length, spine pages, and outline entries
// (page, depth, title length, UTF-8 title) terminated by a zero page.
// Then exactly count frames follow, one UTF-8 payload per page, even blank
// pages. An empty initial frame means the requested result is unavailable.
struct ReaderReply {
    uint32_t size, width, height;
};
