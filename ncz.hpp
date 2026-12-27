#pragma once
// Streams an NCZ (compressed NCA inside an NSZ) back into the original NCA bytes.
// Handles both solid (one zstd stream) and block compression. Plain C++ and zstd so it can be tested on a PC.
#include <zstd.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

struct NczSection { uint64_t offset, size, type, pad; uint8_t key[16], counter[16]; };
// Re-encrypts len bytes found at this offset of the NCA.
typedef void (*NczCrypt)(const NczSection&, uint64_t offset, uint8_t* data, size_t len);

// How large an NCZ gets once unpacked: where its last section ends. 0 when the header is bad.
inline uint64_t nczSize(FILE* f, uint64_t offset) {
    char magic[8];
    uint64_t count, end = 0;
    if (fseeko(f, offset + 0x4000, SEEK_SET) || fread(magic, 1, 8, f) != 8 || memcmp(magic, "NCZSECTN", 8)
        || fread(&count, 8, 1, f) != 1 || count > 64) return 0;
    for (NczSection s; count; count--) {
        if (fread(&s, sizeof s, 1, f) != 1) return 0;
        if (s.offset + s.size > end) end = s.offset + s.size;
    }
    return end;
}

class Ncz {
    static const size_t HEADER = 0x4000;  // stored as is
    FILE* f = nullptr;
    uint64_t left = 0, pos = 0;
    NczCrypt crypt;
    ZSTD_DStream* z = ZSTD_createDStream();
    std::vector<uint8_t> header = std::vector<uint8_t>(HEADER), in = std::vector<uint8_t>(ZSTD_DStreamInSize());
    ZSTD_inBuffer input = {nullptr, 0, 0};
    std::vector<NczSection> sections;
    // Block mode only. sizes stays empty for a solid stream.
    std::vector<uint32_t> sizes;
    std::vector<uint8_t> block;
    size_t blockSize = 0, blockPos = 0, next = 0;
    uint64_t unpacked = 0;  // bytes still to come out of the blocks

    bool openBlocks() {
        uint8_t info[4];  // version, type, unused, block size exponent
        uint32_t count;
        if (!take(info, 4) || !take(&count, 4) || !take(&unpacked, 8)) return false;
        if (info[3] < 14 || info[3] > 24 || !count || count > (1u << 20)) return false;
        blockSize = (size_t)1 << info[3];
        if (!unpacked || unpacked > (uint64_t)count * blockSize || unpacked <= (uint64_t)(count - 1) * blockSize) return false;
        sizes.resize(count);
        return take(sizes.data(), count * 4);
    }

    bool loadBlock() {
        if (next >= sizes.size()) return false;
        size_t want = unpacked < blockSize ? unpacked : blockSize, packed = sizes[next++];
        if (!packed || packed > want) return false;
        block.resize(want);
        if (packed == want) {  // did not compress, so it was stored as is
            if (!take(block.data(), want)) return false;
        } else {
            in.resize(packed);
            if (!take(in.data(), packed) || ZSTD_decompress(block.data(), want, in.data(), packed) != want) return false;
        }
        unpacked -= want;
        blockPos = 0;
        return true;
    }

    bool take(void* out, size_t n) {
        if (n > left || fread(out, 1, n, f) != n) return false;
        left -= n;
        return true;
    }

public:
    explicit Ncz(NczCrypt c) : crypt(c) {}
    ~Ncz() { ZSTD_freeDStream(z); }
    Ncz(const Ncz&) = delete;

    // Returns an error text, or nullptr on success.
    const char* open(FILE* file, uint64_t offset, uint64_t size) {
        f = file;
        left = size;
        char magic[8];
        uint64_t count;
        if (fseeko(f, offset, SEEK_SET) || !take(header.data(), HEADER) || !take(magic, 8)
            || memcmp(magic, "NCZSECTN", 8) || !take(&count, 8) || !count || count > 64) return "Bad NCZ header.";
        sections.resize(count);
        if (!take(sections.data(), count * sizeof(NczSection))) return "Bad NCZ header.";
        off_t start = ftello(f);
        if (left >= 8 && fread(magic, 1, 8, f) == 8 && !memcmp(magic, "NCZBLOCK", 8)) {
            left -= 8;
            return openBlocks() ? nullptr : "Bad NCZ block header.";
        }
        if (fseeko(f, start, SEEK_SET) || !z || ZSTD_isError(ZSTD_initDStream(z))) return "Cannot start decompression.";
        return nullptr;
    }

    // Returns the bytes produced, 0 on error or end of data.
    size_t read(uint8_t* out, size_t n) {
        if (pos < HEADER) {
            if (n > HEADER - pos) n = HEADER - pos;
            memcpy(out, &header[pos], n);
            pos += n;
            return n;
        }
        ZSTD_outBuffer output = {out, n, 0};
        if (!sizes.empty()) {
            if (blockPos == block.size() && !loadBlock()) return 0;
            output.pos = block.size() - blockPos < n ? block.size() - blockPos : n;
            memcpy(out, &block[blockPos], output.pos);
            blockPos += output.pos;
        }
        while (sizes.empty() && output.pos < n) {
            if (input.pos == input.size && left) {
                size_t want = left < in.size() ? left : in.size();
                if (!take(in.data(), want)) return 0;
                input = {in.data(), want, 0};
            }
            size_t before = output.pos, used = input.pos;
            if (ZSTD_isError(ZSTD_decompressStream(z, &output, &input))) return 0;
            if (output.pos == before && input.pos == used && !left) break;  // nothing more to get
        }
        for (const NczSection& s : sections) {
            if (s.type != 3 && s.type != 4) continue;  // not encrypted
            uint64_t from = s.offset > pos ? s.offset : pos;
            uint64_t to = s.offset + s.size < pos + output.pos ? s.offset + s.size : pos + output.pos;
            if (from < to) crypt(s, from, out + (from - pos), to - from);
        }
        pos += output.pos;
        return output.pos;
    }
};
