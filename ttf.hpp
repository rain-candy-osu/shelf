#pragma once
// Draws letters from a TrueType font in memory. Plain C++ so it can be tested on a PC.
// shortcut: trusts the font (the console's own), check the offsets before opening one from a file.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// How much of each pixel a letter covers, 0 to 1. x and y are where its top left corner goes.
struct Mask { int x = 0, y = 0, w = 0, h = 0; std::vector<float> cover; };

class Ttf {
    struct Line { float x0, y0, x1, y1; };
    struct Move { float xx = 1, xy = 0, yx = 0, yy = 1, dx = 0, dy = 0; };
    const uint8_t* d = nullptr;
    uint32_t cmap = 0, glyf = 0, loca = 0, hmtx = 0;
    int unitsPerEm = 1, longLoca = 0, widths = 1;

    uint32_t u16(uint32_t at) const { return d[at] << 8 | d[at + 1]; }
    int s16(uint32_t at) const { return (int16_t)u16(at); }
    uint32_t u32(uint32_t at) const { return u16(at) << 16 | u16(at + 2); }
    uint32_t table(const char* name) const {
        for (uint32_t i = 0; i < u16(4); i++) if (!memcmp(d + 12 + i * 16, name, 4)) return u32(12 + i * 16 + 8);
        return 0;
    }

    void outline(int glyph, const Move& m, std::vector<Line>& out, int depth = 0) const {
        auto offset = [&](int i) { return longLoca ? u32(loca + i * 4) : u16(loca + i * 2) * 2; };
        uint32_t p = glyf + offset(glyph);
        if (offset(glyph) == offset(glyph + 1) || depth > 4) return;
        int contours = s16(p);
        p += 10;
        if (contours < 0) {  // made of other glyphs
            for (uint32_t flags = 0x20; flags & 0x20;) {
                flags = u16(p);
                int part = u16(p + 2);
                p += 4;
                Move n;
                float x = 0, y = 0;
                if (flags & 1) { if (flags & 2) x = s16(p), y = s16(p + 2); p += 4; }
                else { if (flags & 2) x = (int8_t)d[p], y = (int8_t)d[p + 1]; p += 2; }
                auto scale = [&] { p += 2; return s16(p - 2) / 16384.f; };
                if (flags & 8) n.xx = n.yy = scale();
                else if (flags & 0x40) n.xx = scale(), n.yy = scale();
                else if (flags & 0x80) n.xx = scale(), n.yx = scale(), n.xy = scale(), n.yy = scale();
                Move both = {m.xx * n.xx + m.xy * n.yx, m.xx * n.xy + m.xy * n.yy, m.yx * n.xx + m.yy * n.yx, m.yx * n.xy + m.yy * n.yy,
                             m.xx * x + m.xy * y + m.dx, m.yx * x + m.yy * y + m.dy};
                outline(part, both, out, depth + 1);
            }
            return;
        }
        std::vector<int> ends(contours);
        for (int& e : ends) e = u16(p), p += 2;
        p += 2 + u16(p);  // skip the hinting program
        int count = contours ? ends.back() + 1 : 0;
        std::vector<uint8_t> flags;
        while ((int)flags.size() < count) {
            uint8_t f = d[p++];
            flags.insert(flags.end(), f & 8 ? d[p++] + 1 : 1, f);
        }
        struct Point { float x, y; bool on; };
        std::vector<Point> points(count);
        std::vector<int> xs(count), ys(count);
        auto coordinates = [&](std::vector<int>& to, int isShort, int same) {
            int v = 0;
            for (int i = 0; i < count; i++) {
                if (flags[i] & isShort) v += flags[i] & same ? d[p] : -d[p], p++;
                else if (!(flags[i] & same)) v += s16(p), p += 2;
                to[i] = v;
            }
        };
        coordinates(xs, 2, 16);
        coordinates(ys, 4, 32);
        for (int i = 0; i < count; i++)
            points[i] = {m.xx * xs[i] + m.xy * ys[i] + m.dx, m.yx * xs[i] + m.yy * ys[i] + m.dy, (flags[i] & 1) != 0};
        auto middle = [](Point a, Point b) { return Point{(a.x + b.x) / 2, (a.y + b.y) / 2, true}; };
        int from = 0;
        for (int end : ends) {
            int n = end + 1 - from;
            auto at = [&](int i) { return points[from + i % n]; };
            Point start = n < 2 ? Point{} : at(0).on ? at(0) : at(n - 1).on ? at(n - 1) : middle(at(0), at(n - 1)), pen = start;
            for (int i = 0; n >= 2 && i < n; i++) {
                Point c = at(i);
                if (!c.on) {  // a curve towards the next point, or halfway to it when that one is a curve too
                    Point to = i + 1 == n ? start : at(i + 1).on ? at(i + 1) : middle(c, at(i + 1)), last = pen;
                    for (int s = 1; s <= 8; s++) {
                        float t = s / 8.f, u = 1 - t;
                        Point next = {u * u * pen.x + 2 * u * t * c.x + t * t * to.x, u * u * pen.y + 2 * u * t * c.y + t * t * to.y, true};
                        out.push_back({last.x, last.y, next.x, next.y});
                        last = next;
                    }
                    pen = to;
                } else {
                    out.push_back({pen.x, pen.y, c.x, c.y});
                    pen = c;
                }
            }
            out.push_back({pen.x, pen.y, start.x, start.y});
            from = end + 1;
        }
    }

public:
    Ttf() = default;
    explicit Ttf(const void* data) : d((const uint8_t*)data) {
        uint32_t maps = table("cmap");
        for (uint32_t i = 0; i < u16(maps + 2); i++) {
            uint32_t map = maps + u32(maps + 4 + i * 8 + 4);
            if (u16(map) == 12 || (u16(map) == 4 && (!cmap || u16(cmap) != 12))) cmap = map;
        }
        glyf = table("glyf"), loca = table("loca"), hmtx = table("hmtx");
        unitsPerEm = u16(table("head") + 18), longLoca = u16(table("head") + 50), widths = u16(table("hhea") + 34);
    }

    // 0 when the font does not have it.
    int find(uint32_t code) const {
        if (cmap && u16(cmap) == 12) {
            for (uint32_t i = 0, p = cmap + 16; i < u32(cmap + 12); i++, p += 12)
                if (code >= u32(p) && code <= u32(p + 4)) return u32(p + 8) + code - u32(p);
        } else if (cmap && code < 0x10000) {
            uint32_t n = u16(cmap + 6), end = cmap + 14, start = end + n + 2, delta = start + n, range = delta + n;
            for (uint32_t i = 0; i < n; i += 2) {
                if (code > u16(end + i)) continue;
                if (code < u16(start + i)) return 0;
                uint32_t r = u16(range + i), g = r ? u16(range + i + r + (code - u16(start + i)) * 2) : code;
                return g || !r ? (g + u16(delta + i)) & 0xFFFF : 0;
            }
        }
        return 0;
    }

    float width(int glyph, float size) const { return u16(hmtx + std::min(glyph, widths - 1) * 4) * size / unitsPerEm; }

    // x and y are the pen's place on the line the letters stand on.
    Mask draw(int glyph, float x, float y, float size) const {
        std::vector<Line> lines;
        float s = size / unitsPerEm;
        outline(glyph, {s, 0, 0, -s, x, y}, lines);
        Mask out;
        if (lines.empty()) return out;
        float left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;
        for (const Line& l : lines) {
            left = std::min({left, l.x0, l.x1}), right = std::max({right, l.x0, l.x1});
            top = std::min({top, l.y0, l.y1}), bottom = std::max({bottom, l.y0, l.y1});
        }
        out.x = std::floor(left), out.y = std::floor(top);
        out.w = (int)std::ceil(right) - out.x + 2, out.h = (int)std::ceil(bottom) - out.y + 1;
        // Each line adds the area to its right, so a running sum along a row gives the coverage.
        std::vector<float> area(out.w * out.h);
        for (Line l : lines) {
            float sign = l.y0 < l.y1 ? 1 : -1;
            if (l.y0 == l.y1) continue;
            if (sign < 0) std::swap(l.x0, l.x1), std::swap(l.y0, l.y1);
            l.x0 -= out.x, l.x1 -= out.x, l.y0 -= out.y, l.y1 -= out.y;
            float slope = (l.x1 - l.x0) / (l.y1 - l.y0);
            for (int row = l.y0; row < l.y1; row++) {
                float from = std::max<float>(row, l.y0), to = std::min<float>(row + 1, l.y1);
                float a = l.x0 + (from - l.y0) * slope, b = l.x0 + (to - l.y0) * slope;
                if (a > b) std::swap(a, b);
                // The area right of the line and left of x, for each unit of height.
                auto upTo = [&](float x) { return x <= a ? 0 : x >= b ? x - (a + b) / 2 : (x - a) * (x - a) / 2 / (b - a); };
                float before = 0;
                for (int col = a; col < out.w; col++) {
                    float now = upTo(col + 1) - upTo(col);
                    area[row * out.w + col] += (now - before) * (to - from) * sign;
                    if (col >= b) break;
                    before = now;
                }
            }
        }
        for (int r = 0; r < out.h; r++) {
            float sum = 0;
            for (int c = 0; c < out.w; c++) sum += area[r * out.w + c], area[r * out.w + c] = std::min(1.f, std::fabs(sum));
        }
        out.cover = std::move(area);
        return out;
    }
};

inline std::vector<uint32_t> codepoints(const std::string& s) {
    std::vector<uint32_t> out;
    for (unsigned char c : s) {
        if ((c & 0xC0) == 0x80 && !out.empty()) out.back() = out.back() << 6 | (c & 0x3F);
        else out.push_back(c < 0x80 ? c : c & (c >= 0xF0 ? 7 : c >= 0xE0 ? 15 : 31));
    }
    return out;
}
