// Run `make icons` to render Honey. All geometry uses a 128-unit canvas.
// The CC0 veneer scans are credited in resources/wood/credits.txt.
#include <QDir>
#include <QImage>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {
using namespace std;

double sat(double x) { return clamp(x, 0., 1.); }

double ramp(double a, double b, double x) {
    auto t = sat((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}

double sq(double x) { return x * x; }

double bell(double x, double r) { return exp(-sq(x / r)); }

double pool(double x, double r) { return exp(-max(0., x) / r); }

struct Color {
    double r = 0, g = 0, b = 0;

    Color operator*(double t) const { return {r * t, g * t, b * t}; }

    Color operator+(Color c) const { return {r + c.r, g + c.g, b + c.b}; }

    Color add(double amt) const { return {r + amt, g + amt, b + amt}; }

    Color tone(double amt) const { return {r + amt, g + amt * .87, b + amt * .67}; }
};

Color mix(Color a, Color b, double t) { return a * (1 - t) + b * t; }

struct Scan {
    QImage map;

    Scan(const char *name, int dimension)
        : map(QImage("resources/wood/" + QString(name) + ".png")
                  .convertToFormat(QImage::Format_Grayscale8)) {
        if (map.size() != QSize(dimension, dimension))
            qFatal("Expected a %d px square wood scan for %s", dimension, name);
    }

    double operator()(double x, double y) const {
        int ix = int(x), iy = int(y);
        double fx = x - ix, fy = y - iy;
        auto a = map.constScanLine(iy) + ix, b = map.constScanLine(iy + 1) + ix;
        return (a[0] + fx * (a[1] - a[0])) * (1 - fy) + (b[0] + fx * (b[1] - b[0])) * fy;
    }
};

double grain(int panel, double along, double across) {
    static const Scan cherry("cherry", 3072), maple("maple-detail", 2048);
    // Each board has an independent cut, parallel to its long edge.
    constexpr array<int, 5> left = {145, 618, 60, 1200, 460}, top = {350, 890, 2090, 2490, 1240};
    double a = cherry(left[panel] + 10 * along, top[panel] + 11 * across) - 182.9;
    double b = maple(132 + 12 * along, 90 + panel * 110 + 13 * across) - 209.1;
    return 18 * tanh((a * 2.28 + b * 1.04) / 18);
}

double noise(int i, int j) {
    unsigned t = unsigned(i) * 0x7f4a7c15u + unsigned(j) * 0x85ebca6bu;
    t = (t ^ (t >> 16)) * 0x7feb352du;
    t = (t ^ (t >> 15)) * 0x846ca68bu;
    return double((t ^ (t >> 16)) & 65535) / 32768. - 1;
}

// Signed distance and outward unit normal for a rounded rectangle.
struct Edge {
    double d, x, y;
};

Edge edge(double u, double v, double a, double b, double r) {
    double dx = abs(u) - a + r, dy = abs(v) - b + r;
    if (dx > 0 && dy > 0) {
        double h = sqrt(dx * dx + dy * dy);
        return {h - r, copysign(dx / h, u), copysign(dy / h, v)};
    }
    if (dx > dy)
        return {dx - r, copysign(1., u), 0};
    return {dy - r, 0, copysign(1., v)};
}

constexpr double angle = 14 * numbers::pi / 180, floorY = 103.35;

struct Book {
    double x, y, a, b, r, c, s;
    Color dye;
    int index;

    Book(double left, double w, double h, double radius, double tilt, Color col, int i)
        : a(w * .5), b(h * .5), r(radius), c(cos(tilt)), s(sin(tilt)), dye(col), index(i) {
        // Support of a round-cornered book is the support of its inset box
        // plus the corner radius. Touch both tangent planes exactly.
        x = left + (a - r) * c + (b - r) * s + r;
        y = floorY - ((b - r) * c + (a - r) * s + r);
    }

    struct Point {
        double u, v;
        Edge e;
    };

    Point sample(double px, double py) const {
        double u = c * (px - x) - s * (py - y), v = s * (px - x) + c * (py - y);
        return {u, v, edge(u, v, a, b, r)};
    }
};

struct Scene {
    // Mitered case. The aperture is the outer profile inset by exactly twelve on every edge.
    static constexpr double rail = 12, depth = 4.85;
    // Open up the gap and simplify the foil at launcher sizes.
    const bool small;
    const array<Book, 3> books;

    explicit Scene(int pixels)
        : small(pixels <= 32),
          books{{Book(25.6, 20.4, 67, 2.15, 0, {200, 71, 49}, 0),
                 Book(small ? 49.5 : 48.65, small ? 21.25 : 22.1, 75, 2.15, 0, {39, 132, 131}, 1),
                 Book(70.75, 19.55, 64, 2.15, angle, {220, 148, 53}, 2)}} {}

    Color frame(double x, double y, Edge e) const {
        double a = 56 - abs(x - 64), b = 54 - abs(y - 64);
        const bool cross = b < a;
        int board = cross ? (y < 64 ? 0 : 1) : (x < 64 ? 2 : 3);
        double across = cross ? b : a, along = cross ? x : y;
        double g = grain(board, along, across);
        double d = -e.d, inside = rail - d;
        double nl = -e.y * .85 - e.x * .36;
        // Round the outside and the inner lip separately. Broad light from above left.
        double light = (17 - 37 * y / 128. - 5 * x / 128.) + .8 * g;
        light += (-14 + nl * 41) * ramp(2.1, 0, d) + bell(d - 1.42, .5) * (9 + 8 * nl);
        light += (-10 - nl * 38) * ramp(1.46, 0, inside) + bell(inside - .87, .34) * (9 - 9 * nl);
        light -= 22 * ramp(.55, 0, d);
        light += 4 * bell(inside - 1.8, 1.4);
        double join = a - b;
        light += 5 * bell(join - .38, .26) - 11 * bell(join, .27);
        return Color{221, 161, 91}.tone(light);
    }

    Color interior(double x, double y, double t) const {
        double dx = 44 - abs(x - 64), dy = 42 - abs(y - 64);
        bool face = t < depth;
        double shade = 1, contact = 1;
        for (auto &book : books) {
            double near = book.sample(x, y).e.d;
            double dist = book.sample(x - (face ? .75 : 3.), y - (face ? -.1 : 3.9)).e.d;
            shade *= 1 - (face ? .18 : .37) * pool(dist, face ? 2.3 : 3.25);
            contact *= 1 - (face ? .57 : .24) * pool(near, face ? .7 : 1.8);
        }
        if (!face) {
            auto back = Color{147, 87, 43}.tone(grain(4, y, x - 20) * .73);
            double light = (.97 - .54 * pool(y - 22 - depth, 7.2)) * (1 - .36 * pool(dx - depth, 4.5)) *
                           (1 - .52 * pool(106 - depth - y, 4.1)) * (1 - .14 * pool(t - depth, .63));
            return back * (light * shade * contact);
        }
        bool bottom = dy <= dx && y > 64;
        bool top = dy <= dx && y <= 64;
        int board = bottom ? 1 : top ? 0 : x < 64 ? 2 : 3;
        double r = t / depth;
        double base = bottom ? 1.01 : top ? .39 : x < 64 ? .61 : .74;
        double bright =
            base * (1 - .39 * r) * (1 - .26 * pool(abs(dx - dy), 2.2)) * (1 - .25 * pool(depth - t, .63));
        if (!top && !bottom)
            bright *= 1 - .46 * pool(y - 23, 9);
        double g = grain(board, bottom || top ? x : y, rail + t * 2.15);
        return Color{233, 176, 105}.tone(g * .85) * (bright * shade * contact);
    }

    Color binding(const Book &book, Book::Point p) const {
        double u = p.u / book.a, h = book.b + p.v;
        double v = book.b - p.v, de = -p.e.d;
        double f = 1 - .24 * pow(abs(u), 3.2) - .049 * u + .05 * bell(u + .43, .48);
        f -= .06 * bell(u - .84, .11) + .035 * bell(u + .87, .083);
        f += .025 * bell(u - .947, .059);
        f -= .065 * pool(h, 6) + .12 * pool(v, 4);
        f += (-.18 - .23 * p.e.x - .34 * p.e.y) * ramp(1.4, 0, de);
        f -= .13 * pool(de, .31);
        f += .075 * bell(h - 1.27, .6) - .048 * bell(h - 2.2, .42);
        f += .036 * bell(v - 1.9, .7) - .036 * bell(v - 2.85, .39);
        double tuft = noise(int((p.u + 13) * 7), int(h * 7));
        double thread = sin(2 * numbers::pi * (p.u * 3.6 + .07 * tuft)) * sin(2 * numbers::pi * h * 4.15);
        double tooth = tuft * 6 + thread * 8 + 2.8 * noise(int(p.u * 2 + 50), int(h * 2));
        auto cloth = book.dye * f;
        cloth = cloth.add(8 * bell(u + .45, .26) + tooth * .83);
        // Hot-stamped gold rules gently follow the crown of each spine.
        double bow = .52 * sq(u);
        double ends = min(h + bow, v - bow);
        double band = ends - 9.4;
        double width = small ? 2.3 : 1.75;
        double rule = abs(band) - width;
        if (!small)
            rule = min(rule, abs(band - 3.45) - .28);
        if (book.index == 1 && v < h)
            rule = min(rule, abs(v - bow - 16.65) - (small ? 1.65 : 1.18));
        double line = max(rule, abs(p.u) - book.a + 1.55);
        if (line <= 0) {
            auto foil = mix(Color{208, 142, 54}, Color{255, 224, 145}, .85 - .46 * u - .57 * u * u);
            foil = foil.add(tooth * .53 + 14 * bell(u - .44, .25) + 12 * bell(u + .26, .36));
            return foil.add((h < v ? -1 : 1) * copysign(1., band) * 24 * pool(-line, .27));
        }
        if (!small)
            cloth = cloth * (1 - .26 * pool(line, .24));
        return cloth;
    }

    Color draw(double x, double y, bool &opaque) const {
        auto e = edge(x - 64, y - 64, 56, 54, 18);
        opaque = e.d <= 0;
        if (!opaque)
            return {};
        double t = -e.d - rail;
        if (t <= 0)
            return frame(x, y, e);
        for (auto &book : books) {
            auto p = book.sample(x, y);
            if (p.e.d > 0)
                continue;
            auto ink = binding(book, p);
            double shade = 1;
            if (book.index == 1)
                shade *= 1 - .27 * pool(books[2].sample(x, y).e.d, 1.4);
            if (book.index == 2)
                shade *= 1 - .17 * pool(books[1].sample(x, y).e.d, 1.4);
            return ink * shade;
        }
        return interior(x, y, t);
    }

    void verify() const {
        const auto &b = books[2];
        double a = b.a - b.r, h = b.b - b.r;
        double left = b.x - b.c * a - b.s * h - b.r;
        double low = b.y + b.s * a + b.c * h + b.r;
        double side = books[1].x + books[1].a;
        double gap = books[1].x - books[1].a - books[0].x - books[0].a;
        if (abs(side - left) > 1e-9 || abs(low - floorY) > 1e-9 || gap < 2.6 || floorY >= 106 ||
            2 * b.x - left >= 106)
            qFatal("Invalid book spacing or contact with the case");
    }
};

int channel(double x) { return int(clamp(x, 0., 255.) + .5); }

QImage render(int size) {
    Scene scene(size);
    scene.verify();
    // Average only the covered samples for straight-alpha PNGs.
    int n = max(2, int(ceil(896. / size)));
    QImage result(size, size, QImage::Format_ARGB32);
    for (int y = 0; y < size; ++y) {
        auto row = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < size; x++) {
            Color color;
            int count = 0;
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    bool hit;
                    Color c =
                        scene.draw((x + (i + .5) / n) * 128 / size, (y + (j + .5) / n) * 128 / size, hit);
                    color = color + c;
                    count += hit;
                }
            if (count)
                color = color * (1. / count);
            row[x] = qRgba(channel(color.r), channel(color.g), channel(color.b),
                           channel(255. * count / (n * n)));
        }
    }
    return result;
}
} // namespace

int main(int argc, char **argv) {
    QDir dir("resources/icons/library");
    if (argc < 2 || !dir.mkpath("."))
        return 1;
    for (int i = 1; i < argc; ++i) {
        int size = QString::fromLatin1(argv[i]).toInt();
        if (size < 1 || size > 4096)
            return 1;
        const QString file = dir.filePath(QString::number(size) + ".png");
        if (!render(size).save(file)) {
            qCritical("Failed to write %s", qPrintable(file));
            return 1;
        }
    }
}
