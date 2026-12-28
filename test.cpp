#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <clocale>
#include <cstring>
#include "copy.hpp"
#include "paths.hpp"
#include "config.hpp"
#include "lang.hpp"
#include "pfs0.hpp"
#include "nspstream.hpp"
#include <openssl/sha.h>
#include "nca.hpp"
#include "snake.hpp"
#include "records.hpp"
#include "ncz.hpp"
#include "tickets.hpp"
#include "dbi.hpp"
#include "text.hpp"
#include "stream.hpp"
#include "net.hpp"
#include "titledb.hpp"
#include "update.hpp"
#include <unistd.h>
#include "backend.hpp"
// Talks to tools/shelfbackend.py over stdin and stdout, the way the console does over USB.
static int backendClient() {
    Backend b;
    b.send = [](const void* p, size_t n) {
        uint32_t len = n;
        return fwrite(&len, 4, 1, stdout) == 1 && fwrite(p, 1, n, stdout) == n && !fflush(stdout);
    };
    b.receive = [](void* p, size_t n) { return fread(p, 1, n, stdin) == n; };
    std::vector<std::string> names;
    assert(b.list(names) && names.size() == 1 && names[0] == "x y.nsp");
    // Reading through the stream must not ask the server for more than the caller wants.
    FILE* f = openRange(SIZE_UNKNOWN, [&](uint64_t at, void* out, size_t n) {
        assert(at + n <= 10);
        return b.read(names[0], at, out, n);
    });
    char got[4];
    assert(f && !fseeko(f, 3, SEEK_SET) && fread(got, 1, 4, f) == 4 && !memcmp(got, "3456", 4));
    fclose(f);
    assert(b.read(names[0], 8, got, 4) && !memcmp(got, "89\0\0", 4));  // past the end: zeros
    assert(b.report(1000, 2000, names[0], "Installed."));
    b.exit();
    return 0;
}
// Reads Librarian's HTTP or FTP server the way the console does.
static int netClient(const std::string& url) {
    CURL* c = curl_easy_init();
    std::string body;
    request(c, url, body);
    assert(!curl_easy_perform(c));
    std::string file;
    if (url.rfind("ftp", 0) == 0) {
        assert(body == "-r--r--r-- 1 ftp ftp 10 Jan 01 00:00 x y [1]#.nsp\n");  // curl turns CRLF into LF
        file = url + "x%20y%20%5B1%5D%23.nsp";
    } else {
        std::vector<Link> links = htmlLinks(body, url);
        assert(links.size() == 1 && links[0].name == "x y [1]#.nsp");
        file = links[0].url;
    }
    assert(remoteSize(c, file) == 10);
    char got[5];
    assert(remoteRead(c, file, 3, got, 5) && !memcmp(got, "34567", 5));
    assert(!remoteSize(c, url + "hidden.nsp"));
    curl_easy_cleanup(c);
    return 0;
}
// A server that drops connections; see test_net.py.
static int lostClient(const std::string& url) {
    CURL* c = curl_easy_init();
    static int ticks, lost;
    std::string got(300000, 0), body, want;
    for (int i = 0; i < 300000; i++) want += (char)(i % 251);
    {
        NetTick tick([](bool l) { ticks++, lost += l; return true; });
        assert(remoteSize(c, url + "flaky") == 400000);
        assert(remoteRead(c, url + "flaky", 100, &got[0], 299900) && !memcmp(got.data(), &want[100], 299900));
        assert(lost && !netLost && !netGaveUp);  // cut twice, then whole
        lost = 0;
        assert(!remoteRead(c, url + "missing", 0, &got[0], 5) && !lost);  // a clear answer is not tried again
        netPatience = 1;
        time_t start = time(nullptr);
        assert(!remoteRead(c, "http://127.0.0.1:1/", 0, &got[0], 5) && netGaveUp && lost);
        for (int i = 0; i < 9; i++) assert(!remoteRead(c, "http://127.0.0.1:1/", 0, &got[0], 5));
        assert(time(nullptr) - start < 6);
    }
    NetTick tick([](bool) { return ++ticks < 20; });  // cancelled while the server says nothing
    ticks = 0;
    time_t start = time(nullptr);
    assert(!remoteRead(c, url + "silent", 0, &got[0], 5) && time(nullptr) - start < 4);  // asked often
    curl_easy_cleanup(c);
    return 0;
}
static void flip(const NczSection&, uint64_t, uint8_t* d, size_t n) { while (n--) *d++ ^= 0xFF; }
int main(int argc, char** argv) {
    setlocale(LC_CTYPE, "C.UTF-8");  // the console starts like this, a PC does not
    if (argc > 1 && std::string(argv[1]) == "backend") return backendClient();
    if (argc > 2 && std::string(argv[1]) == "net") return netClient(argv[2]);
    if (argc > 2 && std::string(argv[1]) == "lost") return lostClient(argv[2]);
    {
        std::vector<std::string> names = {"Pokémon Black 2", "OMORI", "POKÉMON Scarlet", "Игра.nsp"};
        auto is = [&](const char* text, int from, int at, int nth, int total) {
            Match m = findMatch(names, text, from);
            return m.at == at && m.nth == nth && m.total == total;
        };
        assert(is("pokemon", 0, 0, 1, 2) && is("Pokémon", 1, 2, 2, 2) && is("pokemon", 3, 0, 1, 2));  // goes round
        assert(is("игра", 0, 3, 1, 1) && is("ИГРА", 4, 3, 1, 1) && is("zelda", 0, -1, 0, 0) && !findMatch({}, "a", 0).total);
    }
    assert(parentDir("sdmc:/", "sdmc:/") == "sdmc:/");
    assert(parentDir("sdmc:/switch/", "sdmc:/") == "sdmc:/");
    assert(parentDir("sdmc:/switch/a b/", "sdmc:/") == "sdmc:/switch/");
    assert(formatSize(0) == "0 B");
    assert(formatSize(333824) == "326 KB");
    assert(formatSize(3LL << 30) == "3.00 GB");
    assert(safeName("a/b: c?. ") == "a_b_ c_");
    assert(safeName("...") == "unnamed");
    assert(asciiName("Pok\xc3\xa9mon \xc3\x89t\xc3\xa9") == "Pokemon Ete");
    assert(asciiName("\xe6\x97\xa5\xe6\x9c\xac!\xe2\x84\xa2") == "__!_");

    assert(!system("rm -rf t_tmp && mkdir -p t_tmp/src/sub/empty t_tmp/dst && head -c 200000 /dev/urandom > t_tmp/src/sub/big && : > t_tmp/src/zero"));
    assert(copyTree("t_tmp/src/", "t_tmp/dst/"));
    assert(!system("diff -r t_tmp/src t_tmp/dst"));
    assert(!copyTree("t_tmp/missing/", "t_tmp/dst/"));
    assert(removeContents("t_tmp/dst/"));
    assert(!system("test -d t_tmp/dst && test -z \"$(ls -A t_tmp/dst)\""));
    assert(!system("rm -rf t_tmp"));

    // one 3-byte file called "a"
    unsigned char nsp[] = {'P','F','S','0', 1,0,0,0, 2,0,0,0, 0,0,0,0,
        0,0,0,0,0,0,0,0, 3,0,0,0,0,0,0,0, 0,0,0,0, 0,0,0,0, 'a',0, 'x','y','z'};
    std::vector<PfsFile> files;
    FILE* f = fmemopen(nsp, sizeof nsp, "rb");
    assert(readPfs0(f, files) && files.size() == 1 && files[0].name == "a" && files[0].offset == 42);
    fclose(f);
    f = fmemopen(nsp, sizeof nsp - 1, "rb");  // truncated
    assert(!readPfs0(f, files));
    fclose(f);

    Meta base{0x1000, 0, 0x80, 5}, up1{0x1800, 1, 0x81, 5}, up2{0x1800, 2, 0x81, 5}, dlc{0x2001, 0, 0x82, 4}, old;
    std::vector<Meta> next;
    assert(planRecords({}, base, next, old).empty() && next.size() == 1);
    assert(!planRecords({}, up1, next, old).empty());                 // no base game
    assert(!planRecords({base}, base, next, old).empty());            // already there
    assert(planRecords({base, up1, dlc}, up2, next, old).empty());
    assert(next.size() == 3 && old.version == 1 && next[1].id == dlc.id && next[2].version == 2);
    assert(!planRecords({base, up2}, up1, next, old).empty());        // downgrade
    up1.storage = 4;
    assert(!planRecords({base, up1}, up2, next, old).empty());        // old update on NAND

    // A forwarder package, checked the way the console does: from the headers down to every hash.
    const NcaTools tools = {[](const void* d, size_t n) { std::array<uint8_t, 32> h; SHA256((const uint8_t*)d, n, h.data()); return h; },
                            [](uint8_t* header) { header[0] = 0xAA; }};
    const uint64_t title = 0x0512345678ABC000;
    std::string big(70000, 'x'), program = Nca(tools).addPfs0({{"main", big}, {"main.npdm", "n"}}, 0x10000)
        .addRomfs({{"nextNroPath", "sdmc:/a b.nro"}, {"nextArgv", "\"sdmc:/a b.nro\""}}).finish(0, title);
    std::string control = Nca(tools).addRomfs({{"control.nacp", std::string(0x4000, 'c')}, {"icon_AmericanEnglish.dat", big}}).finish(2, title);
    std::string made = applicationPackage(tools, title, program, control);
    FILE* package = fmemopen(&made[0], made.size(), "rb");
    std::vector<PfsFile> parts;
    assert(readPackage(package, parts) && parts.size() == 3);
    fclose(package);
    for (const PfsFile& part : parts) {
        std::string nca = made.substr(part.offset, part.size);
        auto num = [](const std::string& s, size_t at, int n) { uint64_t v = 0; memcpy(&v, &s[at], n); return v; };
        auto digest = [&](const std::string& s) { auto h = tools.hash(s.data(), s.size()); return std::string((char*)h.data(), 32); };
        char id[3];
        snprintf(id, sizeof id, "%02x", (uint8_t)digest(nca)[0]);
        assert(part.name.substr(0, 2) == id && (uint8_t)nca[0] == 0xAA);
        assert(nca.substr(0x200, 4) == "NCA3" && num(nca, 0x208, 8) == nca.size() && num(nca, 0x210, 8) == title);
        for (int i = 0; i < 4 && num(nca, 0x240 + i * 16, 4); i++) {
            size_t from = num(nca, 0x240 + i * 16, 4) * 0x200, to = num(nca, 0x244 + i * 16, 4) * 0x200;
            std::string fs = nca.substr(0x400 + i * 0x200, 0x200), body = nca.substr(from, to - from);
            assert(from >= 0xC00 && to <= nca.size() && digest(fs) == nca.substr(0x280 + i * 32, 32));
            if (fs[2] == 1) {
                std::string hashes = body.substr(0, num(fs, 0x38, 8)), data = body.substr(num(fs, 0x40, 8), num(fs, 0x48, 8));
                assert(digest(hashes) == fs.substr(8, 32) && hashBlocks(tools, data, num(fs, 0x28, 4)) == hashes);
                assert(data.substr(0, 4) == "PFS0");
                continue;
            }
            assert(digest(body.substr(0, 0x4000)) == fs.substr(0xC8, 32));
            for (int l = 0; l < 5; l++) {
                size_t at = num(fs, 0x18 + l * 24, 8), next = num(fs, 0x30 + l * 24, 8), size = (num(fs, 0x38 + l * 24, 8) + 0x3FFF) / 0x4000 * 0x4000;
                std::string want = hashBlocks(tools, body.substr(next, size), 0x4000);
                assert(body.compare(at, want.size(), want) == 0);
            }
            // Look the second file up by its hash, as the console would.
            std::string rom = body.substr(num(fs, 0x90, 8), num(fs, 0x98, 8)), name = &part == &parts[0] ? "nextArgv" : "icon_AmericanEnglish.dat";
            uint32_t hash = 123456789;
            for (unsigned char c : name) hash = (hash >> 5 | hash << 27) ^ c;
            size_t table = num(rom, 0x38, 8), entry = num(rom, num(rom, 0x28, 8) + hash % (num(rom, 0x30, 8) / 4) * 4, 4);
            while (entry != 0xFFFFFFFF && rom.substr(table + entry + 0x20, num(rom, table + entry + 0x1C, 4)) != name) entry = num(rom, table + entry + 0x18, 4);
            assert(entry != 0xFFFFFFFF);
            std::string found = rom.substr(num(rom, 0x48, 8) + num(rom, table + entry + 8, 8), num(rom, table + entry + 16, 8));
            assert(found == (&part == &parts[0] ? "\"sdmc:/a b.nro\"" : big));
        }
    }

    std::vector<uint8_t> nca(0x4000 + 300000);
    for (size_t j = 0; j < nca.size(); j++) nca[j] = j * 7 + j / 999;
    std::vector<uint8_t> packed(nca.begin(), nca.begin() + 0x4000), body(ZSTD_compressBound(300000));
    body.resize(ZSTD_compress(body.data(), body.size(), &nca[0x4000], 300000, 3));
    uint64_t count = 1;
    NczSection sec = {0x4100, 1000, 3, 0, {}, {}};
    auto add = [&](const void* p, size_t n) { packed.insert(packed.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
    add("NCZSECTN", 8); add(&count, 8); add(&sec, sizeof sec); add(body.data(), body.size());
    // Same NCA again in block mode: 16 KB blocks, one of them stored uncompressed.
    std::vector<uint8_t> blocks(packed.begin(), packed.end() - body.size()), data;
    std::vector<uint32_t> sizes;
    for (size_t at = 0x4000; at < nca.size(); at += 0x4000) {
        size_t len = nca.size() - at < 0x4000 ? nca.size() - at : 0x4000;
        std::vector<uint8_t> c(ZSTD_compressBound(len));
        size_t n = ZSTD_compress(c.data(), c.size(), &nca[at], len, 3);
        if (at == 0x4000 || n >= len) c.assign(&nca[at], &nca[at] + len), n = len;
        data.insert(data.end(), c.begin(), c.begin() + n);
        sizes.push_back(n);
    }
    uint8_t info[4] = {2, 1, 0, 14};
    uint32_t blockCount = sizes.size();
    uint64_t unpacked = nca.size() - 0x4000;
    auto put = [&](const void* p, size_t n) { blocks.insert(blocks.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
    put("NCZBLOCK", 8); put(info, 4); put(&blockCount, 4); put(&unpacked, 8); put(sizes.data(), sizes.size() * 4);
    put(data.data(), data.size());

    for (size_t j = 0x4100; j < 0x4100 + 1000; j++) nca[j] ^= 0xFF;  // what the "decryption" should give
    auto unpack = [&](std::vector<uint8_t>& src) {
        FILE* in = fmemopen(src.data(), src.size(), "rb");
        Ncz ncz(flip);
        std::vector<uint8_t> got, chunk(5000);
        if (!ncz.open(in, 0, src.size()))
            while (size_t n = ncz.read(chunk.data(), chunk.size())) got.insert(got.end(), chunk.begin(), chunk.begin() + n);
        fclose(in);
        return got;
    };
    assert(unpack(packed) == nca);
    assert(unpack(blocks) == nca);
    FILE* sized = fmemopen(packed.data(), packed.size(), "rb");
    assert(nczSize(sized, 0) == 0x4100 + 1000 && nczSize(sized, 1) == 0);
    fclose(sized);
    blocks.resize(blocks.size() - 100);  // truncated file
    assert(unpack(blocks).size() < nca.size());

    assert(!system("rm -rf t_ops && mkdir -p t_ops/a/sub t_ops/b && echo hi > t_ops/a/sub/f"));
    assert(paste("t_ops/a", "t_ops/b/", false).empty());
    assert(!system("diff -r t_ops/a t_ops/b/a"));
    assert(!paste("t_ops/a", "t_ops/b/", false).empty());       // never overwrites
    assert(!paste("t_ops/a", "t_ops/a/sub/", false).empty());   // not into itself
    assert(paste("t_ops/a/sub/f", "t_ops/b/", true).empty());
    assert(!system("test -f t_ops/b/f && test ! -e t_ops/a/sub/f && rm -rf t_ops"));

    assert(progressText(50, 100, 0, 0).find("50%") != std::string::npos);
    std::string line = progressText(1 << 20, 3 << 20, 1, 2.5 * (1 << 20));
    assert(line.find("00:02") != std::string::npos && line.find("cur. 2.50") != std::string::npos);
    assert(progressText(3 << 20, 0, 1, 0) == "3.0 MB");
    assert(!system("rm -rf t_c && mkdir -p t_c/a t_c/b && head -c 300000 /dev/urandom > t_c/a/f"));
    assert(treeSize("t_c/a") == 300000);
    copyTick = [](size_t) { return false; };
    assert(!paste("t_c/a", "t_c/b/", false).empty());
    copyTick = nullptr;
    assert(!system("test -z \"$(ls -A t_c/b)\" && rm -rf t_c"));  // cancel leaves nothing behind

    settings[LOOK_COLOR].value = 2; ftpPassword = "se=cret1"; skipVersion = "0.41";
    assert(saveConfig("t_cfg"));
    settings[LOOK_COLOR].value = 0; ftpPassword.clear(); skipVersion.clear();
    loadConfig("t_cfg");
    assert(settings[LOOK_COLOR].value == 2 && ftpPassword == "se=cret1" && skipVersion == "0.41");
    assert(!system("printf 'color=99\nsort=x\njunk\n' > t_cfg"));
    loadConfig("t_cfg");
    assert(settings[LOOK_COLOR].value == 2 && settings[LOOK_SORT].value == 0);  // bad values ignored
    remove("t_cfg");

    std::string tag = std::string(RELEASES) + "/tag/v";
    assert(releaseVersion(tag + "0.41") == "0.41" && releaseVersion(tag + "0.41-beta").empty() && releaseVersion(tag + "../x").empty());
    assert(releaseVersion("https://example.com/tag/v9.0").empty() && releaseVersion(RELEASES).empty());
    assert(newerVersion("0.41", "0.40") && newerVersion("0.40", "0.4") && newerVersion("1.0", "0.99") && newerVersion("0.40.1", "0.40"));
    assert(!newerVersion("0.40", "0.40") && !newerVersion("0.31", "0.40") && !newerVersion("", "0.40"));
    auto nro = [](size_t size, const char* magic) {
        std::string data(0x40, 0);
        data.replace(0x10, 4, magic, 4), data[0x18] = 0x40;
        FILE* f = fopen("t_nro", "wb");
        fwrite(data.data(), 1, size, f), fclose(f);
        return wholeNro("t_nro");
    };
    assert(nro(0x40, "NRO0") && !nro(0x3F, "NRO0") && !nro(0x10, "NRO0") && !nro(0x40, "<htm"));
    remove("t_nro");

    bool haveBase = false;
    auto results = runQueue({"update", "base"}, [&](const std::string& n) -> std::string {
        if (n == "base") haveBase = true;
        return haveBase ? "Installed." : "Install the base game first.";
    });
    assert(results.size() == 2 && results[1].first == "update" && results[1].second == "Installed.");
    assert(runQueue({"a", "b"}, [](const std::string&) { return std::string("Cancelled."); }).size() == 1);
    assert(runQueue({"dlc"}, [](const std::string&) { return std::string("Install the base game first."); }).size() == 1);

    // two files, "a" = "xy" at 0 and "b" = "z" at 3 (one byte of padding)
    std::vector<uint8_t> pkg = {'P','F','S','0', 2,0,0,0, 4,0,0,0, 0,0,0,0};
    auto word = [&](uint64_t v, int n) { while (n--) pkg.push_back(v), v >>= 8; };
    word(3, 8); word(1, 8); word(2, 4); word(0, 4);
    word(0, 8); word(2, 8); word(0, 4); word(0, 4);
    for (char c : {'a', '\0', 'b', '\0', 'x', 'y', '_', 'z'}) pkg.push_back(c);
    for (size_t step : {1, 7, 1000}) {
        NspStream s;
        std::string got;
        s.onTable = [](const std::vector<PfsFile>& fs) { return fs.size() == 2; };
        s.onData = [&](const PfsFile& file, uint64_t, const uint8_t* d, size_t n) { got += file.name + std::string((const char*)d, n) + ";"; return true; };
        for (size_t p = 0; p < pkg.size(); p += step) assert(s.feed(&pkg[p], std::min(step, pkg.size() - p)));
        assert(s.done() && got == (step == 1 ? "ax;ay;bz;" : "axy;bz;"));
    }
    std::vector<uint8_t> tik(0x2C0), cert(0x700);
    assert(isTicketFile("ab.tik") && isTicketFile("ab.cert") && !isTicketFile("ab.nca"));
    assert(checkTickets({}).empty());
    assert(checkTickets({{"ab.tik", tik}, {"ab.cert", cert}}).empty());
    assert(!checkTickets({{"ab.tik", tik}}).empty());                       // no certificate
    assert(!checkTickets({{"ab.tik", tik}, {"cd.cert", cert}}).empty());    // someone else's
    assert(!checkTickets({{"ab.tik", {1, 2}}, {"ab.cert", cert}}).empty()); // cut short

    assert(isPackageName("a.XCZ") && isPackageName("a.nsp") && !isPackageName(".xci") && !isPackageName("a.zip"));
    // An XCI: header, root table naming "secure", and one file "a" = "xyz" inside it.
    auto hfs = [](const std::string& name, const std::string& body) {
        std::string t = "HFS0";
        auto le = [&](uint64_t v, int n) { while (n--) t += (char)v, v >>= 8; };
        le(1, 4); le(name.size() + 1, 4); le(0, 4); le(0, 8); le(body.size(), 8); le(0, 4); le(0, 4); le(0, 8);
        t += std::string(32, 0) + name + '\0' + body;
        return t;
    };
    for (size_t base : {0, 0x1000}) {
        std::string xci(base + 0x200, 0);
        uint64_t root = 0x200;
        memcpy(&xci[base + 0x100], "HEAD", 4);
        memcpy(&xci[base + 0x130], &root, 8);
        xci += hfs("secure", hfs("a", "xyz"));
        f = fmemopen(xci.data(), xci.size(), "rb");
        assert(readPackage(f, files) && files.size() == 1 && files[0].name == "a" && files[0].size == 3);
        assert(!xci.compare(files[0].offset, 3, "xyz"));
        fclose(f);
        f = fmemopen(xci.data(), xci.size() - 1, "rb");  // truncated
        assert(!readPackage(f, files));
        fclose(f);
    }

    assert(safeEntry("a/b") && safeEntry("a..b") && !safeEntry("../a") && !safeEntry("a/../../b") && !safeEntry("/a") && !safeEntry("x:/a"));
    assert(iniValue("[s]\r\nTitleId = 0100ABCD\r\n", "titleid") == "0100ABCD" && iniValue("a=1", "b").empty());
    assert(!system("rm -rf t_z && mkdir -p t_z/in/sub t_z/out t_z/saves/g && printf 'TitleId=0100D9F01D474000\n' > t_z/in/.dbi_save_info.ini "
                   "&& echo data > t_z/in/sub/f && cd t_z/in && python3 -m zipfile -c ../saves/g/b.zip .dbi_save_info.ini sub"));
    std::vector<std::string> zips;
    findZips("t_z/saves/", 3, zips);
    assert(zips.size() == 1 && backupTitle(zips[0]) == 0x0100D9F01D474000ull);
    assert(extractArchive(zips[0], "t_z/out/", ".dbi_").empty());
    assert(!system("test \"$(cat t_z/out/sub/f)\" = data && test ! -e t_z/out/.dbi_save_info.ini"));
    assert(!extractArchive(zips[0], "t_z/out/", ".dbi_").empty());  // never overwrites
    assert(!system("rm -rf t_z/out && mkdir t_z/out && python3 -c \"import zipfile;zipfile.ZipFile('t_z/evil.zip','w').writestr('../x','1')\""));
    assert(!extractArchive("t_z/evil.zip", "t_z/out/").empty());
    assert(!system("test ! -e t_z/x && rm -rf t_z"));
    // Non-English names come out, with or without the zip's UTF-8 flag.
    assert(!system("rm -rf t_u && mkdir -p t_u/a t_u/b && python3 -c \""
                   "import zipfile;z=zipfile.ZipFile('t_u/z.zip','w');[z.writestr(n,'x') for n in ['plain','caf\\u00e9','\\u65e5\\u672c']];z.close();"
                   "d=bytearray(open('t_u/z.zip','rb').read());"
                   "[d.__setitem__(i+o+1,d[i+o+1]&~8) for s,o in ((b'PK\\x03\\x04',6),(b'PK\\x01\\x02',8)) for i in range(len(d)) if d[i:i+4]==s];"
                   "open('t_u/n.zip','wb').write(d)\""));
    assert(extractArchive("t_u/z.zip", "t_u/a/").empty() && extractArchive("t_u/n.zip", "t_u/b/").empty());
    assert(treeSize("t_u/a") == 3 && treeSize("t_u/b") == 3);
    setlocale(LC_CTYPE, "C");  // a name that cannot be read is an error, never a silent skip
    assert(!system("rm -rf t_u/a && mkdir t_u/a"));
    assert(!extractArchive("t_u/z.zip", "t_u/a/").empty());
    setlocale(LC_CTYPE, "C.UTF-8");
    assert(!system("rm -rf t_u"));

    // A write that fills the first part splits the file once, and nothing is lost or repeated.
    static int splits;
    splitBig = [](const std::string&) { splits++; return true; };
    fatLimit = 10;
    assert(!system("printf abcdefghijklmnopqrstuvwxy > t_big"));
    assert(copyFile("t_big", "t_big2") && splits == 1 && !system("cmp t_big t_big2"));
    splitBig = nullptr, fatLimit = 0xFFFF0000;
    remove("t_big"), remove("t_big2");

    // A save written in pieces: a commit after every few blocks, and the files come out the same.
    static int commits;
    commitNow = [] { commits++; return true; };
    commitEvery = 0x20000;
    assert(!system("rm -rf t_p && mkdir -p t_p/in/sub t_p/a t_p/b && head -c 700000 /dev/urandom > t_p/in/sub/big && for i in 1 2 3 4 5 6 7 8 9; do echo $i > t_p/in/$i; done"
                   " && cd t_p/in && python3 -m zipfile -c ../z.zip sub 1 2 3 4 5 6 7 8 9"));
    assert(copyTree("t_p/in/", "t_p/a/") && commits == 6 && !system("diff -r t_p/in t_p/a"));  // 43 blocks and 9 small files
    commits = 0, uncommitted = 0;
    assert(extractArchive("t_p/z.zip", "t_p/b/").empty() && commits == 6 && !system("diff -r t_p/in t_p/b"));
    commitNow = [] { return false; };
    assert(!copyFile("t_p/in/sub/big", "t_p/c") && !extractArchive("t_p/z.zip", "t_p/b/x").empty());
    commitNow = nullptr;
    assert(archiveSize("t_p/z.zip") == 700018 && archiveSize("t_p/in/1") == -1 && archiveSize("t_p/missing") == -1);
    assert(!system("python3 -c \"d=bytearray(open('t_p/z.zip','rb').read());d[5000]^=1;open('t_p/bad.zip','wb').write(d)\""));
    assert(archiveSize("t_p/bad.zip") == -1);
    assert(!system("rm -rf t_p"));

    assert(cardName({{"ab.cnmt.nca", 1}, {"0123456789abcdef0000000000000000.tik", 1}}) == "Game card 0123456789abcdef");
    assert(cardName({{"x.nca", 1}, {"fedcba9876543210ffffffffffffffff.cnmt.nca", 1}}) == "Game card fedcba9876543210");
    assert(titlesStatus(1, 2, "Cancelled. Nothing was installed.") == "Cancelled. 1 of 2 titles installed.");
    assert(titlesStatus(0, 2, "Writing failed.") == "0 of 2 titles installed. Writing failed.");

    assert(dbiSavesFolder("missing") == "sdmc:/switch/DBI/saves/");

    assert(joinLines(splitLines("a\r\nb\n")) == "a\r\nb\n" && splitLines("a\r\nb\n").size() == 3);
    assert(printable("a\t\x1b\xc3\xa9\r") == "a    ??");
    std::vector<uint8_t> bytes;
    assert(parseHex("0A ff10", bytes) && bytes == std::vector<uint8_t>({10, 255, 16}));
    assert(!parseHex("0 A", bytes) && !parseHex("0", bytes) && !parseHex("zz", bytes) && !parseHex("", bytes));
    assert(hexRow(16, (const uint8_t*)"AB", 2).rfind("00000010  41 42", 0) == 0 && hexRow(0, (const uint8_t*)"0123456789abcdef", 16).size() <= 76);

    assert(iniSet("", "s", "k", "v") == "[s]\nk=v\n");
    assert(iniSet("[a]\nx=1\n[s]\nk = old\ny=2\n", "s", "k", "v") == "[a]\nx=1\n[s]\nk=v\ny=2\n");
    assert(iniSet("[s]\ny=2\n[z]\n", "s", "k", "v") == "[s]\ny=2\nk=v\n[z]\n");
    assert(iniSet("[s]\nk=v\ny=2\n", "s", "k", "") == "[s]\ny=2\n" && iniSet("", "s", "k", "") == "");

    std::string head = pfs0Header({{"a.nca", 3}, {"b.tik", 2}});
    std::string built = head + "xyzuv";
    f = fmemopen(built.data(), built.size(), "rb");
    assert(readPfs0(f, files) && files.size() == 2 && files[1].name == "b.tik" && files[1].offset == head.size() + 3);
    fclose(f);
    f = openRange(built.size(), [&](uint64_t at, void* out, size_t n) { memcpy(out, built.data() + at, n); return true; });
    assert(readPfs0(f, files) && files.size() == 2 && !fseeko(f, files[1].offset, SEEK_SET));
    char two[2];
    assert(fread(two, 1, 2, f) == 2 && !memcmp(two, "uv", 2) && fread(two, 1, 1, f) == 0);
    fclose(f);
    auto links = htmlLinks("<a href=\"../\">up</a><a href=\"?C=M\">s</a><a href='My%20Game.nsp'>g</a><a href=\"sub/\">d</a>"
                           "<a href=\"http://other/x.nsp\">o</a><a href=\"/dir/b.xci\">b</a>", "http://h/dir/");
    assert(links.size() == 3 && links[0].name == "My Game.nsp" && links[1].dir && links[2].url == "http://h/dir/b.xci");
    links = htmlLinks("<a href=\"Tom%20&amp;%20Jerry.nsp\">t</a>", "http://h/dir/");
    assert(links.size() == 1 && links[0].name == "Tom & Jerry.nsp" && links[0].url == "http://h/dir/Tom%20&%20Jerry.nsp");
    auto listed = urlList("http://h/a.nsp\r\n# note\nhttp://h/id/9#Nice%20name.nsp\n");
    assert(listed.size() == 2 && listed[1].name == "Nice name.nsp" && listed[1].url == "http://h/id/9");

    auto latest = latestVersions("id|rightsId|version\n0100000000002000|x|0\n0100000000002800|x|131072\n"
                                 "0100000000002800|x|65536\n0100000000003001|x|999999\n");
    assert(latest.size() == 1 && latest[0x0100000000002000ull] == 131072);

    std::map<uint64_t, std::string> titles;
    TitleScanner scanner;
    scanner.found = [&](uint64_t id, const std::string& name) { titles[id] = name; };
    std::string json = "{\n    \"1\": {\n        \"id\": \"0100000000002000\",\n        \"name\": \"A \\\"b\\\" \\u00e9\\ud83d\\ude00\",\n    },\n"
                       "    \"2\": {\n        \"id\": \"0100000000004000\",\n        \"name\": null,\n    },\n"
                       "    \"3\": {\n        \"id\": null,\n        \"name\": \"No id\",\n    }\n}\n";
    for (char c : json) scanner.feed(&c, 1);  // cut anywhere
    assert(titles.size() == 1 && titles[0x0100000000002000ull] == "A \"b\" \u00e9\U0001F600");
    assert(jsonText("cut \\u00") == "cut " && jsonText("cut \\") == "cut ");

    // The easter egg: the code, turning, eating, growing and every way to lose.
    Konami code;
    auto typed = [&](std::vector<int> keys) { int done = 0; for (int key : keys) done += code.press(key); return done; };
    assert(typed({UP, UP, DOWN, DOWN, LEFT, RIGHT, LEFT, RIGHT, 'B', 'A'}) == 1);
    assert(typed({UP, UP, UP, DOWN, DOWN, LEFT, RIGHT, LEFT, RIGHT, 'B', 'A'}) == 1);
    assert(typed({UP, UP, DOWN, LEFT, DOWN, LEFT, RIGHT, LEFT, RIGHT, 'B', 'A'}) == 0);
    Snake snake;
    snake.turn(LEFT);  // cannot turn back into itself
    for (int i = 0; i < 7; i++) assert(snake.step(0));
    assert(snake.body.front().x == 19 && snake.body.size() == 6 && !snake.step(0));
    snake = Snake();
    snake.apple = {13, 8};
    assert(snake.step(3) && snake.eaten == 1 && snake.body.size() == 7 && snake.tail == snake.body.back());
    assert(std::find(snake.body.begin(), snake.body.end(), snake.apple) == snake.body.end());
    snake.turn(UP), snake.turn(LEFT);
    assert(snake.step(0) && snake.step(0));
    snake.turn(DOWN);
    assert(!snake.step(0));  // bit itself
    snake = Snake();
    snake.body = {{1, 0}, {1, 1}, {0, 1}, {0, 0}};
    snake.going = UP, snake.turns = {LEFT};
    assert(snake.step(0));  // may follow its own end

    // Every translation fits its place on the screen, can be drawn, and keeps the names and numbers.
    int languages = settings[LANGUAGE].choices.size(), wrong = 0;
    assert(languages == sizeof TEXTS[0].in / sizeof *TEXTS[0].in);
    for (const Text& t : TEXTS)
        for (int l = 0; l < languages; l++) {
            std::string text = t.in[l], shown = glyphs(text), english = t.in[0];
            bool good = !text.empty() && shown.size() <= (size_t)(t.width ? t.width : 74)
                && std::count(shown.begin(), shown.end(), '?') == std::count(text.begin(), text.end(), '?');
            for (char c = '1'; c <= '9'; c++)
                good = good && (english.find(std::string("%") + c) != std::string::npos)
                            == (text.find(std::string("%") + c) != std::string::npos || text.find(std::string("&") + c) != std::string::npos);
            if (!good) wrong++, fprintf(stderr, "%d %zu: %s\n", l, shown.size(), t.in[l]);
        }
    assert(!wrong);
    for (const char* name : settings[LANGUAGE].choices) assert(glyphs(name).find('?') == std::string::npos);
    assert(tr("Installed.") == "Installed.");
    settings[LANGUAGE].value = 1;
    assert(tr("Installed.") == "Installato." && tr("  Update v3: FAILED, a file has the wrong size")
           == "  Aggiornamento v3: ERRORE, un file ha la dimensione sbagliata");
    for (const Text& t : TEXTS) {  // no pattern is hidden behind an earlier one
        auto fill = [](std::string text) {
            for (size_t i = 0; i + 1 < text.size(); i++)
                if (strchr("%&", text[i]) && isdigit((unsigned char)text[i + 1])) text.replace(i, 2, "7");
            return text;
        };
        if (tr(fill(t.in[0])) != fill(t.in[1])) { fprintf(stderr, "hidden: %s\n", t.in[0]); wrong++; }
    }
    assert(!wrong);
    assert(tr("3 of 4 done. Move failed.") == "3 di 4 completati. Spostamento non riuscito." && tr("4 of 4 done. ") == "4 di 4 completati. ");
    assert(tr("Delete the user Tools?") == "Eliminare l'utente Tools?");  // a name stays as it is
    assert(tr("a.nsp: Not enough free space there.") == "a.nsp: Spazio libero insufficiente.");
    assert(tr("Could not delete them (0x1a).") == "Eliminazione non riuscita (0x1a)." && tr("Something new") == "Something new");
    settings[LANGUAGE].value = 0;
    assert(glyphs("\u00c8 \u0416 \u0410 \u65e5 \xb3").size() == 9 && glyphs("\u0410\u65e5\xb3") == "A?\xb3");
    assert(column("\u00e8", 3) == "\u00e8  " && column("abcd", 3) == "abc");
    static uint16_t font[256][16];
    addGlyphs(font);
    assert(font[(unsigned char)glyphs("\u0413")[0]][0] == 0x0FFF && font['A'][0] == 0);
    assert(glyphs("\u2502\u2500\u250c\u2510\u2514\u2518\u251c\u2524\u00b0\ue000") == "\xb3\xc4\xda\xbf\xc0\xd9\xc3\xb4\xf8\xf9");  // what frame() prints

    NspStream bad;
    assert(!bad.feed((const uint8_t*)"this is not a package", 21));
}
