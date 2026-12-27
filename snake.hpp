#pragma once
// The easter egg: a copy of the console's own crash screen whose OK button turns into a snake.
// Sizes, colors and timing were measured on the real screen. Plain C++ so it can be tested on a PC.
#include <deque>
#include "ttf.hpp"

enum { UP, RIGHT, DOWN, LEFT, NO_TURN = -1 };

// Fed one press at a time (a direction, or 'A' or 'B'), true when the last ten were the code.
struct Konami {
    int at = 0;
    bool press(int key) {
        static const int CODE[] = {UP, UP, DOWN, DOWN, LEFT, RIGHT, LEFT, RIGHT, 'B', 'A'};
        at = key == CODE[at] ? at + 1 : key != UP ? 0 : at == 2 ? 2 : 1;
        if (at < 10) return false;
        at = 0;
        return true;
    }
};

struct Snake {
    // The button is six cells long and lies in the last row, so it already is a snake.
    static constexpr int COLUMNS = 20, ROWS_ = 9, CELL = 61, X = 30, Y = 45;
    struct Cell { int x, y; bool operator==(const Cell& o) const { return x == o.x && y == o.y; } };
    std::deque<Cell> body = {{12, 8}, {11, 8}, {10, 8}, {9, 8}, {8, 8}, {7, 8}};  // the head first
    Cell tail = {7, 8};  // where the end was before the last step
    Cell apple = {10, 1};
    int going = RIGHT, eaten = 0;
    std::deque<int> turns;

    void turn(int to) {
        int last = turns.empty() ? going : turns.back();
        if (to != NO_TURN && to % 2 != last % 2 && turns.size() < 2) turns.push_back(to);
    }

    // False when it hit something, or when there is no room left for an apple.
    bool step(uint32_t random) {
        if (!turns.empty()) going = turns.front(), turns.pop_front();
        Cell head = body.front();
        head.x += going == RIGHT ? 1 : going == LEFT ? -1 : 0;
        head.y += going == DOWN ? 1 : going == UP ? -1 : 0;
        if (head.x < 0 || head.y < 0 || head.x >= COLUMNS || head.y >= ROWS_) return false;
        bool ate = head == apple;
        // The end moves out of the way, unless the snake grows.
        if (std::find(body.begin(), body.end() - !ate, head) != body.end() - !ate) return false;
        body.push_front(head);
        tail = body.back();
        if (!ate) { body.pop_back(); return true; }
        eaten++;
        std::vector<Cell> room;
        for (int y = 0; y < ROWS_; y++)
            for (int x = 0; x < COLUMNS; x++)
                if (std::find(body.begin(), body.end(), Cell{x, y}) == body.end()) room.push_back({x, y});
        if (room.empty()) return false;
        apple = room[random % room.size()];
        return true;
    }
};

class CrashScreen {
public:
    static constexpr int W = 1280, H = 720;
    struct Words { std::string software, snake, ok, exit; };
    Ttf text, icons;
    Words words;
    uint32_t controller = 0xE12C;
    Snake snake;

    // behind is what was on the screen, W * H pixels.
    CrashScreen(Ttf letters, Ttf symbols, Words w, std::vector<uint32_t> behind)
        : text(letters), icons(symbols), words(std::move(w)), before(behind), under(std::move(behind)), px(W * H) {}

    // False when it is over.
    bool update(float seconds, bool a, int turn, uint32_t random) {
        time += seconds, pulse += seconds;
        if (state == FROZEN && time >= FREEZE) enter(ERROR), pulse = 0;
        else if (state == ERROR && time >= FADE && a) enter(STARTING), snake = Snake(), progress = 0, sinceApple = 1;
        else if (state == STARTING || state == PLAYING) {
            snake.turn(turn);
            if (a) { enter(LEAVING); under = before; return true; }
            if (state == STARTING) { if (time >= START) enter(PLAYING); return true; }
            progress += seconds / std::max(0.075f, 0.17f - 0.004f * snake.eaten), sinceApple += seconds;
            if (progress < 1) return true;
            int had = snake.eaten;
            if (!snake.step(random)) {  // its last picture freezes, like the program did
                progress = 1;
                draw();
                under = px;
                died = true;
                enter(FROZEN);
                return true;
            }
            progress -= 1;
            if (snake.eaten > had) sinceApple = 0;
        } else if (state == LEAVING) return time < FADE;
        return true;
    }

    // stride is in pixels.
    void render(uint32_t* out, int stride) {
        float shown = state == FROZEN ? 0 : state == ERROR ? std::min(1.f, time / FADE) : state == LEAVING ? std::max(0.f, 1 - time / FADE) : 1;
        if (state != LEAVING && shown > 0) draw();
        int s = shown * 256;
        for (int y = 0; y < H; y++, out += stride) {
            const uint32_t *a = &under[y * W], *b = &px[y * W];
            if (s == 0 || s == 256) { memcpy(out, s ? b : a, W * 4); continue; }
            for (int x = 0; x < W; x++) {
                uint32_t rb = ((a[x] & 0xFF00FF) * (256 - s) + (b[x] & 0xFF00FF) * s) >> 8 & 0xFF00FF;
                uint32_t g = ((a[x] & 0xFF00) * (256 - s) + (b[x] & 0xFF00) * s) >> 8 & 0xFF00;
                out[x] = 0xFF000000 | rb | g;
            }
        }
    }

private:
    struct Color { float r, g, b; };
    struct Box { float x0, y0, x1, y1; };
    static constexpr float FREEZE = 0.7f, FADE = 0.19f, START = 0.35f, PI = 3.14159265f;
    enum { FROZEN, ERROR, STARTING, PLAYING, LEAVING } state = FROZEN;
    std::vector<uint32_t> before, under, px;
    float time = 0, pulse = 0, progress = 0, sinceApple = 1;
    bool died = false;

    template <class S> void enter(S next) { state = next, time = 0; }

    void blend(int x, int y, Color c, float a) {
        if (x < 0 || y < 0 || x >= W || y >= H || a <= 0) return;
        uint32_t& p = px[y * W + x];
        auto mix = [&](int shift, float to) { float from = p >> shift & 255; return (uint32_t)(from + (to - from) * a + 0.5f) << shift; };
        p = 0xFF000000 | mix(0, c.r) | mix(8, c.g) | mix(16, c.b);
    }

    // The highlight breathes once a second, and its lighter side slowly turns around.
    struct Highlight {
        float base, right, down, cx, cy;
        Color at(float x, float y) const {
            float u = std::clamp(base + (right * (x - cx) + down * (y - cy)) * (1.1f - base), 0.f, 1.f);
            return {30 + 122 * u, 145 + 105 * u, 198 + 50 * u};
        }
    };
    Highlight highlight(float cx, float cy, float w, float h) const {
        float angle = -2 * PI * pulse / 5.5f;
        return {0.5f + 0.5f * std::cos(2 * PI * (pulse - 0.23f)), 0.16f * std::cos(angle) / w, 0.16f * std::sin(angle) / h, cx, cy};
    }

    // paint(x, y, distance from the edge, negative inside) for every pixel up to `around` outside the edge and
    // `deep` inside it. What lies deeper is left alone, or filled with one color.
    template <class F> void eachPixel(Box b, float radius, int around, float deep, F paint, uint32_t fill = 0) {
        float cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, hw = (b.x1 - b.x0) / 2 - radius, hh = (b.y1 - b.y0) / 2 - radius;
        for (int y = b.y0 - around; y < b.y1 + around; y++) {
            float in = std::min(y - b.y0, b.y1 - y - 1), cut = in >= radius ? deep : std::max(deep, radius);
            int from = std::ceil(b.x0 + cut), to = in >= deep ? (int)(b.x1 - cut) : from;
            if (fill && from < to) std::fill(&px[y * W + from], &px[y * W + to], fill);
            for (int x = b.x0 - around; x < b.x1 + around; x++) {
                if (x == from && from < to) x = to;
                float dx = std::fabs(x + 0.5f - cx) - hw, dy = std::fabs(y + 0.5f - cy) - hh;
                float corner = dx > 0 && dy > 0 ? std::sqrt(dx * dx + dy * dy) : std::max(dx, dy);
                paint(x, y, corner - radius);
            }
        }
    }

    // The boxes as one shape: first every glow, then every border, then every inside.
    void outline(const std::vector<Box>& boxes, float scale, float filled, const Highlight& light) {
        for (const Box& b : boxes)
            eachPixel({b.x0, b.y0 + 0.7f, b.x1, b.y1 + 0.7f}, 8 * scale, 7, 0, [&](int x, int y, float d) {
                if (d <= 0 || d > 7 || x < 0 || y < 0 || x >= W || y >= H) return;
                Color c = light.at(x, y);
                float a = 0.25f * std::exp(-d / 1.8f);
                if ((px[y * W + x] >> 8 & 255) < c.g * a) blend(x, y, c, a);  // glows do not add up
            });
        for (const Box& b : boxes)
            eachPixel(b, 8 * scale, 1, 6 * scale, [&](int x, int y, float d) { if (d > -6 * scale && d < 0.5f) blend(x, y, light.at(x, y), std::min(1.f, 0.5f - d)); });
        for (const Box& b : boxes)
            eachPixel({b.x0 + 5 * scale, b.y0 + 5 * scale, b.x1 - 5 * scale, b.y1 - 5 * scale}, 3 * scale, 1, 1,
                      [&](int x, int y, float d) { blend(x, y, {0, 24 * filled, 32 * filled}, std::min(1.f, 0.5f - d)); },
                      0xFF000000 | (uint32_t)(24 * filled + 0.5f) << 8 | (uint32_t)(32 * filled + 0.5f) << 16);
    }

    void put(const Mask& m, float a) {
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++) blend(m.x + x, m.y + y, {255, 255, 255}, m.cover[y * m.w + x] * a);
    }

    float width(const std::string& s, float size) const {
        float w = 0;
        for (uint32_t c : codepoints(s)) w += text.width(text.find(c), size);
        return w;
    }

    void write(const std::string& s, float x, float y, float size, float a = 1) {
        for (uint32_t c : codepoints(s)) {
            int glyph = text.find(c);
            put(text.draw(glyph, x, y, size), a);
            x += text.width(glyph, size);
        }
    }

    // A symbol by the middle of what it draws.
    void icon(uint32_t code, float cx, float cy, float size, float a = 1) {
        int glyph = icons.find(code);
        Mask m = icons.draw(glyph, 0, 0, size);
        if (m.cover.empty()) return;
        put(icons.draw(glyph, cx - (m.x + (m.w - 2) / 2.f), cy - (m.y + (m.h - 1) / 2.f), size), a);
    }

    void footer(const std::string& label, float a) {
        float x = 1218 - width(label, 22);
        write(label, x, 693, 22, a);
        icon(0xE0E0, x - 25, 684.5f, 26.5f, a);
    }

    static float middleX(float column) { return Snake::X + Snake::CELL * (column + 0.5f); }
    static float middleY(float line) { return Snake::Y + Snake::CELL * (line + 0.5f); }

    void draw() {
        std::fill(px.begin(), px.end(), 0xFF000000);
        for (int x = 30; x < 1250; x++) blend(x, 647, {255, 255, 255}, 1);
        bool handheld = controller == 0xE121;
        icon(controller, 90, handheld ? 684 : 687.5f, handheld ? 72 : 46);
        if (!handheld)
            for (int i = 0; i < 4; i++)
                for (int y = 658; y < 666; y++)
                    for (int x = 71; x < 79; x++) {
                        bool edge = x == 71 || x == 78 || y == 658 || y == 665;
                        if (i == 0) blend(x, y, edge ? Color{198, 250, 55} : Color{148, 229, 0}, 1);
                        else if (!edge) blend(x + i * 10, y, {80, 80, 80}, 1);
                    }
        if (state == ERROR) drawError();
        else drawSnake();
    }

    void drawError() {
        float s = 0.9f + 0.1f * std::min(1.f, time / FADE);
        auto X = [&](float x) { return 640 + (x - 640) * s; };
        auto Y = [&](float y) { return 360 + (y - 360) * s; };
        const std::string& message = died ? words.snake : words.software;
        icon(0xE141, X(640), Y(120), 66 * s);
        write(message, X(640) - width(message, 24.15f * s) / 2, Y(338), 24.15f * s);
        outline({{X(457), Y(531), X(823), Y(597)}}, s, 0, highlight(X(640), Y(564), 183 * s, 33 * s));
        write(words.ok, X(640) - width(words.ok, 24 * s) / 2, Y(574), 24 * s);
        footer(words.ok, 1);
    }

    void drawSnake() {
        // From the button (0) to a snake (1).
        float t = state == STARTING ? std::min(1.f, time / START) : 1, k = t * t * (3 - 2 * t);
        auto towards = [&](float from, float to) { return from + (to - from) * k; };
        auto between = [](Snake::Cell a, Snake::Cell b, float p, float& x, float& y) {
            x = middleX(a.x + (b.x - a.x) * p), y = middleY(a.y + (b.y - a.y) * p);
        };
        float hw = towards(30.5f, 26), hh = towards(33, 26), p = state == STARTING ? 1 : progress;
        // Before its first step the snake lies still.
        bool still = snake.tail == snake.body.back() && snake.body.size() == 6;
        std::vector<std::pair<float, float>> path(snake.body.size());
        between(snake.body[1], snake.body[0], still ? 1 : p, path[0].first, path[0].second);
        for (size_t i = 1; i < path.size(); i++) between(snake.body[i], snake.body[i], 0, path[i].first, path[i].second);
        path.push_back(path.back());
        between(snake.tail, snake.body.back(), p, path.back().first, path.back().second);
        std::vector<Box> boxes;  // one for each straight part
        for (size_t i = 0; i + 1 < path.size();) {
            auto [ax, ay] = path[i++];
            while (i + 1 < path.size() && ((path[i].first == ax && path[i + 1].first == ax) || (path[i].second == ay && path[i + 1].second == ay))) i++;
            auto [bx, by] = path[i];
            boxes.push_back({std::min(ax, bx) - hw, std::min(ay, by) - hh, std::max(ax, bx) + hw, std::max(ay, by) + hh});
        }
        if (k < 1) write(words.software, 640 - width(words.software, 24.15f) / 2, 338, 24.15f, std::max(0.f, 1 - time / FADE) * !died);
        if (k < 1 && died) write(words.snake, 640 - width(words.snake, 24.15f) / 2, 338, 24.15f, std::max(0.f, 1 - time / FADE));
        float pop = std::min(1.f, sinceApple / 0.15f);
        icon(0xE141, towards(640, middleX(snake.apple.x)), towards(120, middleY(snake.apple.y)), towards(66, 54) * pop);
        outline(boxes, 1, 1 - k, highlight(640, towards(564, 360), 183, towards(33, 183)));
        // The head counts the apples.
        std::string label = snake.eaten ? std::to_string(snake.eaten) : words.ok;
        float size = towards(24, 20);
        write(label, towards(640, path[0].first) - width(label, size) / 2, towards(574, path[0].second + 8), size);
        if (k < 1) footer(words.ok, 1 - k);
        footer(words.exit, k);
    }
};
