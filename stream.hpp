#pragma once
// A read-only FILE* over anything that can read a byte range, so the installer does not care
// whether a package is on a PC, a server or a game card. Testable on a PC.
#include <cstdio>
#include <cstdint>
#include <functional>

using RangeRead = std::function<bool(uint64_t offset, void* out, size_t n)>;

struct RangeSource { RangeRead read; uint64_t size, pos; };

// For a source that cannot say how long a file is (USB). It is read unbuffered, so nothing past what the caller
// wants is asked for: the server on the computer cannot send what is beyond the end.
static constexpr uint64_t SIZE_UNKNOWN = 1ULL << 60;

inline FILE* openRange(uint64_t size, RangeRead read) {
    static const auto get = [](void* c, char* out, size_t n) -> long {
        RangeSource& s = *(RangeSource*)c;
        if (s.pos >= s.size) return 0;
        if (n > s.size - s.pos) n = s.size - s.pos;
        if (!s.read(s.pos, out, n)) return -1;
        s.pos += n;
        return n;
    };
    static const auto seek = [](void* c, int64_t offset, int whence) -> int64_t {
        RangeSource& s = *(RangeSource*)c;
        int64_t to = offset + (whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)s.pos : (int64_t)s.size);
        if (to < 0) return -1;
        s.pos = to;
        return to;
    };
    static const auto done = [](void* c) -> int { delete (RangeSource*)c; return 0; };
    RangeSource* s = new RangeSource{std::move(read), size, 0};
#ifdef __SWITCH__
    FILE* f = funopen(s, +[](void* c, char* out, size_t n) -> int { return get(c, out, n); }, nullptr,
                      +[](void* c, fpos_t at, int whence) -> fpos_t { return seek(c, at, whence); },
                      +[](void* c) -> int { return done(c); });
#else
    cookie_io_functions_t io = {};
    io.read = [](void* c, char* out, size_t n) -> ssize_t { return get(c, out, n); };
    io.seek = [](void* c, off64_t* at, int whence) -> int {
        int64_t to = seek(c, *at, whence);
        if (to >= 0) *at = to;
        return to < 0 ? -1 : 0;
    };
    io.close = [](void* c) -> int { return done(c); };
    FILE* f = fopencookie(s, "rb", io);
#endif
    if (!f) delete s;
    else if (size == SIZE_UNKNOWN) setvbuf(f, NULL, _IONBF, 0);
    else setvbuf(f, NULL, _IOFBF, 0x100000);
    return f;
}
