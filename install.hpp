#pragma once
// Installs base games, updates and add-ons from an NSP, NSZ, XCI or XCZ to the SD card
// or system memory, with their tickets. No signature patching. Included by main.cpp after frame().
#include "pfs0.hpp"
#include <memory>
#include "records.hpp"
#include "ncz.hpp"
#include "tickets.hpp"

// AES-CTR: first half of the counter comes from the section, second half is the block number.
static void nczCrypt(const NczSection& s, u64 offset, u8* data, size_t len) {
    u8 ctr[16], skip[16] = {};
    memcpy(ctr, s.counter, 8);
    for (int i = 0; i < 8; i++) ctr[15 - i] = (offset >> 4) >> (i * 8);
    Aes128CtrContext aes;
    aes128CtrContextCreate(&aes, s.key, ctr);
    aes128CtrCrypt(&aes, skip, skip, offset & 15);  // start mid-block if needed
    aes128CtrCrypt(&aes, data, data, len);
}

// Where installs go. Set before calling installFile().
static NcmStorageId installTarget = NcmStorageId_SdCard;

// to is one of the choices of the "Default destination" setting.
static void setTarget(int to) {
    installTarget = to == 1 ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
    s64 sd = 0, nand = 0;
    if (to == 2 && R_SUCCEEDED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &sd))
        && R_SUCCEEDED(nsGetFreeSpaceSize(NcmStorageId_BuiltInUser, &nand)) && nand > sd)
        installTarget = NcmStorageId_BuiltInUser;
}

// Kept free on top of what an install needs. On the SD card it covers folders and rounding up to whole blocks.
static u64 spareSpace(NcmStorageId id) { return id == NcmStorageId_BuiltInUser ? 512ULL << 20 : 8ULL << 20; }

// What to say when the content storage refuses something: the file system's results 30 to 45 mean it is full.
static const char* storageError(Result rc, const char* other) {
    return R_MODULE(rc) == 2 && R_DESCRIPTION(rc) >= 30 && R_DESCRIPTION(rc) <= 45 ? "Not enough free space there." : other;
}

static Result newPlaceHolder(NcmContentStorage& cs, const NcmContentId& id, NcmPlaceHolderId& ph, u64 size) {
    Result rc = ncmContentStorageGeneratePlaceHolderId(&cs, &ph);
    return R_FAILED(rc) ? rc : ncmContentStorageCreatePlaceHolder(&cs, &id, &ph, size);
}

static std::string hexId(const NcmContentId& id) {
    char out[33];
    for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", id.c[i]);
    return out;
}

static const PfsFile* findFile(const std::vector<PfsFile>& files, const std::string& name) {
    for (const auto& f : files) if (f.name == name) return &f;
    return nullptr;
}

// A content file on the SD card is a folder of parts marked as one file. Without that mark it is in the way.
static bool dropBrokenContent(NcmContentStorage& cs, const NcmContentId& id) {
    char path[FS_MAX_PATH] = {};
    if (R_FAILED(ncmContentStorageGetPath(&cs, path, sizeof path, &id))) return false;
    // shortcut: assumes the usual Nintendo folder, so an emuMMC with its own is not repaired.
    const char* prefix = "@SdCardContent://";
    struct stat st;
    if (strncmp(path, prefix, strlen(prefix))) return false;
    std::string file = std::string("sdmc:/Nintendo/Contents/") + (path + strlen(prefix));
    // Marking the wrong folder hides everything in it, so only ever touch a content file.
    if (file.size() < 4 || file.compare(file.size() - 4, 4, ".nca") || stat(file.c_str(), &st) || !S_ISDIR(st.st_mode)) return false;
    return R_SUCCEEDED(fsdevSetConcatenationFileAttribute(file.c_str())) && R_SUCCEEDED(ncmContentStorageDelete(&cs, &id));
}

// What to say when a package cannot be read.
static std::string readError(const char* other) {
    return job.cancelled ? "Cancelled. Nothing was installed." : job.lost ? "The connection was lost." : other;
}

// Streams one NCA into a placeholder, checks its SHA-256, then registers it.
// hash is the full expected hash, or null to compare only the half that forms the content id.
static std::string writeContent(FILE* f, const PfsFile& file, u64 size, NcmContentStorage& cs, const NcmContentId& id,
                                const u8* hash, std::vector<NcmContentId>& added) {
    bool has = false;
    if (R_FAILED(ncmContentStorageHas(&cs, &has, &id))) return "Cannot query the content storage.";
    if (has) { job.done += size; return ""; }  // already there, and not ours to remove

    if (!f) return "A content file did not arrive.";

    std::unique_ptr<Ncz> ncz;
    if (file.name.size() > 4 && file.name.substr(file.name.size() - 4) == ".ncz") {
        ncz = std::make_unique<Ncz>(nczCrypt);
        if (const char* bad = ncz->open(f, file.offset, file.size)) return readError(bad);
    } else if (fseeko(f, file.offset, SEEK_SET)) return readError("Cannot read the file.");
    NcmPlaceHolderId ph;
    Result rc = newPlaceHolder(cs, id, ph, size);
    if (R_FAILED(rc)) return storageError(rc, "Cannot create a placeholder.");

    static u8 buf[0x100000];
    Sha256Context sha;
    sha256ContextCreate(&sha);
    std::string error;
    for (u64 done = 0; error.empty() && done < size;) {
        size_t n = std::min<u64>(sizeof buf, size - done);
        n = ncz ? ncz->read(buf, n) : fread(buf, 1, n, f);
        if (!n) error = readError("Cannot read or decompress a content file.");
        else if (R_FAILED(rc = ncmContentStorageWritePlaceHolder(&cs, &ph, done, buf, n))) error = storageError(rc, "Writing failed.");
        sha256ContextUpdate(&sha, buf, n);
        done += n;
        if (error.empty() && !jobTick(n)) error = "Cancelled. Nothing was installed.";
    }
    u8 got[32];
    sha256ContextGetHash(&sha, got);
    if (error.empty() && memcmp(got, hash ? hash : id.c, hash ? 32 : 16)) error = "Hash mismatch: the NSP is damaged or modified.";
    if (error.empty()) {
        rc = ncmContentStorageRegister(&cs, &id, &ph);
        // "Already exists" for content the storage does not have: a leftover that lost its archive bit.
        if (rc == 0x805 && dropBrokenContent(cs, id)) rc = ncmContentStorageRegister(&cs, &id, &ph);
        char text[64];
        snprintf(text, sizeof text, "Cannot register content file %d (0x%x).", (int)added.size() + 1, rc);
        if (R_FAILED(rc)) error = text;
    }
    if (error.empty()) added.push_back(id);
    else ncmContentStorageDeletePlaceHolder(&cs, &ph);
    return error;
}

// Reads the .cnmt file inside a registered meta NCA.
static bool readCnmt(NcmContentStorage& cs, const NcmContentId& id, std::vector<u8>& out) {
    char path[FS_MAX_PATH] = {};
    FsFileSystem fs;
    if (R_FAILED(ncmContentStorageGetPath(&cs, path, sizeof path, &id))
        || R_FAILED(fsOpenFileSystemWithId(&fs, 0, FsFileSystemType_ContentMeta, path, FsContentAttributes_All)))
        return false;
    if (fsdevMountDevice("meta", fs) < 0) { fsFsClose(&fs); return false; }
    bool ok = false;
    if (DIR* d = opendir("meta:/")) {
        while (dirent* e = readdir(d)) {
            if (!strstr(e->d_name, ".cnmt")) continue;
            if (FILE* f = fopen((std::string("meta:/") + e->d_name).c_str(), "rb")) {
                out.resize(0x100000);
                out.resize(fread(out.data(), 1, out.size(), f));
                ok = !ferror(f);
                fclose(f);
            }
            break;
        }
        closedir(d);
    }
    fsdevUnmountDevice("meta");
    return ok;
}

struct Record { NcmContentMetaKey key; u8 storage; u8 pad[7]; };

static NcmContentMetaKey keyOf(const Meta& m) {
    NcmContentMetaKey key = {};
    key.id = m.id;
    key.version = m.version;
    key.type = m.type;
    key.install_type = NcmContentInstallType_Full;
    return key;
}

// Replaces the title's record with this list (ns commands 27 and 16, which libnx does not wrap).
static bool writeRecord(u64 app, const std::vector<Meta>& metas, bool hadRecord) {
    std::vector<Record> records;
    for (const Meta& m : metas) records.push_back({keyOf(m), m.storage, {}});
    struct { u8 event; u8 pad[7]; u64 id; } in = {3, {}, app};  // 3 = installed
    Service srv;
    if (R_FAILED(nsGetApplicationManagerInterface(&srv))) return false;
    Result rc = hadRecord ? serviceDispatchIn(&srv, 27, app) : 0;
    if (R_SUCCEEDED(rc) && !records.empty())
        rc = serviceDispatchIn(&srv, 16, in,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { records.data(), records.size() * sizeof(Record) } });
    serviceClose(&srv);
    return R_SUCCEEDED(rc);
}

static bool readRecord(u64 app, std::vector<Meta>& out) {
    bool any = false;
    if (R_FAILED(nsIsAnyApplicationEntityInstalled(app, &any))) return false;
    s32 count = 0, n = 0;
    if (R_FAILED(nsCountApplicationContentMeta(app, &count))) return !any;  // no record yet
    if (count <= 0) return !any;
    std::vector<NsApplicationContentMetaStatus> status(count);
    if (R_FAILED(nsListApplicationContentMetaStatus(app, 0, status.data(), count, &n)) || n != count) return false;
    for (const auto& m : status) out.push_back({m.application_id, m.version, m.meta_type, m.storageID});
    return true;
}

// Best effort: a failure here only leaves unused files behind.
static void removeOld(NcmContentStorage& cs, NcmContentMetaDatabase& db, const Meta& old) {
    NcmContentMetaKey key = keyOf(old);
    std::vector<NcmContentInfo> infos;
    NcmContentInfo batch[16];
    s32 n = 0;
    while (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&db, &n, batch, 16, &key, infos.size())) && n > 0)
        infos.insert(infos.end(), batch, batch + n);
    if (R_FAILED(ncmContentMetaDatabaseRemove(&db, &key)) || R_FAILED(ncmContentMetaDatabaseCommit(&db))) return;
    for (const auto& info : infos) ncmContentStorageDelete(&cs, &info.content_id);
}

// Hands every ticket to the console, which checks the signatures itself (es command 1, not wrapped by libnx).
static std::string importTickets(const TicketFiles& files) {
    Service es;
    if (files.empty()) return "";
    if (R_FAILED(smGetService(&es, "es"))) return "Cannot open the ticket service.";
    Result rc = 0;
    for (const auto& [name, tik] : files) {
        if (!endsWith(name, ".tik")) continue;
        const std::vector<u8>& cert = files.at(certName(name));  // checkTickets() made sure it is there
        rc = serviceDispatch(&es, 1,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { tik.data(), tik.size() }, { cert.data(), cert.size() } });
        if (R_FAILED(rc)) break;
    }
    serviceClose(&es);
    char text[64];
    snprintf(text, sizeof text, "The console refused the ticket (0x%x).", rc);
    return R_FAILED(rc) ? text : "";
}

static std::string installNsp(FILE* f, const std::vector<PfsFile>& files, NcmContentStorage& cs,
                              NcmContentMetaDatabase& db, std::vector<NcmContentId>& added,
                              const PfsFile& metaFile,  // which of the package's titles
                              u64 staged = 0,  // staged: bytes already written for this package
                              TicketFiles tickets = {}) {  // read from f when there is one
    const PfsFile* meta = &metaFile;
    for (const auto& file : files) {
        if (f && isTicketFile(file.name)) {
            if (file.size > TICKET_FILE_MAX) return "The ticket is damaged.";
            std::vector<u8>& data = tickets[file.name];
            data.resize(file.size);
            if (fseeko(f, file.offset, SEEK_SET) || fread(data.data(), 1, data.size(), f) != data.size())
                return readError("Cannot read the ticket.");
        }
    }
    std::string badTicket = checkTickets(tickets);
    if (!badTicket.empty()) return badTicket;
    u64 reserve = spareSpace(installTarget);
    s64 free = 0;
    if (R_FAILED(nsGetFreeSpaceSize(installTarget, &free)) || (u64)free + staged < meta->size + reserve)
        return "Not enough free space there.";

    NcmContentId metaId;
    for (int i = 0; i < 16; i++) {
        unsigned v;
        if (sscanf(meta->name.c_str() + i * 2, "%2x", &v) != 1) return "Bad metadata file name.";
        metaId.c[i] = v;
    }
    jobStart("Installing", meta->size);
    std::string error = writeContent(f, *meta, meta->size, cs, metaId, nullptr, added);
    if (!error.empty()) return error;

    std::vector<u8> cnmt;
    if (!readCnmt(cs, metaId, cnmt) || cnmt.size() < 0x20) return "Cannot read the content metadata.";
    u64 title;
    u32 version;
    u16 extSize, count;
    memcpy(&title, &cnmt[0], 8);
    memcpy(&version, &cnmt[8], 4);
    memcpy(&extSize, &cnmt[0x0E], 2);
    memcpy(&count, &cnmt[0x10], 2);
    u8 type = cnmt[0x0C];
    if (type != NcmContentMetaType_Application && type != NcmContentMetaType_Patch
        && type != NcmContentMetaType_AddOnContent) return "Only games, updates and add-ons are supported.";
    if (cnmt.size() < 0x20 + (size_t)extSize + count * 0x38u) return "Content metadata is truncated.";

    // Updates and add-ons name their base game at the start of the extended header.
    u64 app = title;
    if (type != NcmContentMetaType_Application) {
        if (extSize < 16) return "Content metadata is truncated.";
        memcpy(&app, &cnmt[0x20], 8);
    }
    std::vector<Meta> now, next;
    Meta add = {title, version, type, installTarget}, old;
    if (!readRecord(app, now)) return "Cannot read what is already installed.";
    std::string refused = planRecords(now, add, next, old);
    if (!refused.empty()) return refused;

    // An NSZ is smaller than what it installs, so check the real sizes too.
    u64 needed = 0;
    for (int i = 0; i < count; i++) {
        NcmContentInfo info;
        memcpy(&info, &cnmt[0x20 + extSize + i * 0x38 + 0x20], sizeof info);
        u64 size = 0;
        ncmContentInfoSizeToU64(&info, &size);
        if (info.content_type != NcmContentType_DeltaFragment) needed += size;
    }
    if ((u64)free + staged < needed + reserve) return "Not enough free space there.";

    job.total += needed;

    std::vector<NcmContentInfo> infos(1);
    infos[0] = {};
    infos[0].content_id = metaId;
    infos[0].size_low = meta->size;
    infos[0].size_high = meta->size >> 32;
    infos[0].content_type = NcmContentType_Meta;
    for (int i = 0; i < count; i++) {
        const u8* p = &cnmt[0x20 + extSize + i * 0x38];
        NcmContentInfo info;
        memcpy(&info, p + 0x20, sizeof info);
        if (info.content_type == NcmContentType_DeltaFragment) continue;
        const PfsFile* nca = findFile(files, hexId(info.content_id) + ".nca");
        u64 size = 0;
        ncmContentInfoSizeToU64(&info, &size);
        if (nca && nca->size != size) return "A content file has the wrong size.";
        if (!nca) nca = findFile(files, hexId(info.content_id) + ".ncz");
        if (!nca) return "A content file is missing.";
        error = writeContent(f, *nca, size, cs, info.content_id, p, added);
        if (!error.empty()) return error;
        infos.push_back(info);
    }

    // Database entry: header, extended header, content list. These types have no child meta entries.
    NcmContentMetaHeader header = {};
    header.extended_header_size = extSize;
    header.content_count = infos.size();
    std::vector<u8> data((u8*)&header, (u8*)&header + sizeof header);
    data.insert(data.end(), cnmt.begin() + 0x20, cnmt.begin() + 0x20 + extSize);
    data.insert(data.end(), (u8*)infos.data(), (u8*)(infos.data() + infos.size()));
    if (type == NcmContentMetaType_Patch) {
        u32 extra;  // room for the update's extended data, left zeroed
        memcpy(&extra, &cnmt[0x20 + 12], 4);
        if (extra > 0x100000) return "Content metadata is invalid.";
        data.resize(data.size() + extra);
    }

    // Last chance to cancel is behind us: nothing below checks for it.
    frame("Installing");
    at(7, 4); say("Registering the title. This step cannot be cancelled.");
    consoleUpdate(NULL);

    NcmContentMetaKey key = keyOf(add);
    bool exists = true;
    if (R_FAILED(ncmContentMetaDatabaseHas(&db, &exists, &key)) || exists) return "A database entry already exists.";
    error = importTickets(tickets);
    if (!error.empty()) return error;
    bool stored = R_SUCCEEDED(ncmContentMetaDatabaseSet(&db, &key, data.data(), data.size()))
               && R_SUCCEEDED(ncmContentMetaDatabaseCommit(&db));
    bool listed = stored && writeRecord(app, next, !now.empty());
    if (!listed) {
        bool restored = !stored || now.empty() || writeRecord(app, now, true);
        ncmContentMetaDatabaseRemove(&db, &key);
        ncmContentMetaDatabaseCommit(&db);
        return restored ? "Could not register the title."
                        : "Could not register, and the old record was not restored. Check this title.";
    }
    if (old.id) removeOld(cs, db, old);
    return "";
}

static std::vector<const PfsFile*> metaFiles(const std::vector<PfsFile>& files) {
    std::vector<const PfsFile*> out;
    for (const auto& file : files)
        if (file.name.size() == 41 && file.name.substr(32) == ".cnmt.nca") out.push_back(&file);
    return out;
}

// Installs every title in the package. A failed title leaves nothing behind, the others stay.
static std::string installTitles(FILE* f, const std::vector<PfsFile>& files, NcmContentStorage& cs,
                                 NcmContentMetaDatabase& db) {
    std::vector<const PfsFile*> metas = metaFiles(files);
    if (metas.empty()) return "No content metadata in this package.";
    std::map<std::string, const PfsFile*> byName;
    std::vector<std::string> queue;
    for (const PfsFile* m : metas) byName[m->name] = m, queue.push_back(m->name);
    // runQueue retries an update or add-on that came before its base game.
    auto results = runQueue(queue, [&](const std::string& name) {
        std::vector<NcmContentId> added;
        std::string status = installNsp(f, files, cs, db, added, *byName[name]);
        if (status.empty()) return std::string("Installed.");
        for (const auto& id : added) ncmContentStorageDelete(&cs, &id);
        return status;
    });
    size_t ok = 0;
    std::string error;
    for (const auto& r : results) {
        if (r.second == "Installed.") ok++;
        else if (error.empty() || r.second.rfind("Cancelled", 0) == 0) error = r.second;
    }
    if (ok == metas.size()) return "Installed.";
    if (metas.size() == 1) return error;
    return titlesStatus(ok, metas.size(), error);
}

// Returns "Installed." or why it was not. Closes f.
static std::string installStream(FILE* f) {
    std::string status;
    std::vector<PfsFile> files;
    NcmContentStorage cs;
    NcmContentMetaDatabase db;
    ncmInitialize();
    if (!f || !readPackage(f, files)) status = readError("This is not a readable package.");
    else if (R_FAILED(ncmOpenContentStorage(&cs, installTarget))) status = "Cannot open the content storage.";
    else {
        if (R_FAILED(ncmOpenContentMetaDatabase(&db, installTarget))) status = "Cannot open the database.";
        else {
            status = installTitles(f, files, cs, db);
            ncmContentMetaDatabaseClose(&db);
        }
        ncmContentStorageClose(&cs);
    }
    ncmExit();
    if (f) fclose(f);
    return status;
}

static std::string installFile(const std::string& path) {
    jobStart("Installing", 0);
    return installStream(fopen(path.c_str(), "rb"));
}

// For packages picked in the file browser, which the user may have set to be deleted once installed.
static std::string installPicked(const std::string& path) {
    std::string status = installFile(path);
    if (status == "Installed." && settings[INSTALL_CLEAN].value) remove(path.c_str());
    return status;
}


// Adds what has to be read and what it takes up once installed.
static void addSizes(FILE* f, u64& transfer, u64& size) {
    std::vector<PfsFile> files;
    if (!f || !readPackage(f, files)) return;
    for (const auto& file : files) {
        transfer += file.size;
        if (hasExt(file.name, ".nca")) size += file.size;
        if (hasExt(file.name, ".ncz")) size += std::max(nczSize(f, file.offset), file.size);
    }
}

enum class Asked { Start, Back, Quit };
struct InstallOptions { int to, dark = 0, leave = 0; };

// DBI's screen before an install.
static Asked askInstall(PadState& pad, u64 transfer, u64 size, const std::vector<std::string>& names, InstallOptions& options) {
    struct Option { const char* label; std::vector<std::pair<const char*, int>> choices; int* value; };
    const Option list[] = {
        {"Install location", {{"NAND", 1}, {"SD", 0}, {"AUTO", 2}}, &options.to},  // numbered as in the settings
        {"Turn off screen", {{"No", 0}, {"Yes", 1}}, &options.dark},
        {"Exit Shelf after", {{"No", 0}, {"Yes", 1}}, &options.leave}};
    constexpr int START = 3, SHOWN = 20;
    int sel = START;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) return Asked::Quit;
        if (k & HidNpadButton_B) return Asked::Back;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % (START + 1);
        if (k & HidNpadButton_AnyUp) sel = (sel + START) % (START + 1);
        if ((k & HidNpadButton_A) && sel == START) return Asked::Start;
        int step = (k & (HidNpadButton_A | HidNpadButton_AnyRight)) ? 1 : (k & HidNpadButton_AnyLeft) ? -1 : 0;
        if (step && sel < START) {
            const Option& o = list[sel];
            int n = o.choices.size(), at = 0;
            while (o.choices[at].second != *o.value) at++;
            *o.value = o.choices[(at + step + n) % n].second;
        }

        frame("Install options");
        auto label = [](const char* text) { return column(tr(text), 23) + ": "; };
        row(7, label("Total transfer size") + formatSize(transfer), "", false);
        row(8, label("Total install size") + formatSize(size), "", false);
        for (int i = 0; i < START; i++) {
            row(10 + i, label(list[i].label), "", i == sel);
            for (size_t c = 0; c < list[i].choices.size(); c++) {
                std::string text = tr(list[i].choices[c].first);
                bool chosen = list[i].choices[c].second == *list[i].value;
                text = glyphs(column(std::string((8 - std::min<int>(8, glyphs(text).size())) / 2, ' ') + text, 8));
                at(10 + i, 28 + 13 * c);
                printf("%s%s%s%s", !chosen && i == sel ? SELECT : NORMAL, DIM, chosen ? "\x1b[7m" : "", text.c_str());
                fputs(NORMAL, stdout);
            }
        }
        row(14, tr("Start install"), "", sel == START);
        for (int i = 0; i < (int)names.size() && i < SHOWN; i++) { at(17 + i, 3); printf(DIM "%.76s", glyphs(names[i]).c_str()); }
        if (names.size() > SHOWN) { at(17 + SHOWN, 3); printf("+%d", (int)names.size() - SHOWN); }
        fputs(NORMAL, stdout);
        at(42, 4); say("A - start, left / right - change, B - back");
        consoleUpdate(NULL);
    }
    return Asked::Quit;
}

using Results = std::vector<std::pair<std::string, std::string>>;

// Asks how to install, then installs. open and run get an index into names; results has the names back.
// Quit when the user asked to leave Shelf, which after a failure they are kept from, to see what went wrong.
static Asked installAll(PadState& pad, const std::vector<std::string>& names, const std::function<FILE*(size_t)>& open,
                        const std::function<std::string(size_t)>& run, Results& results) {
    u64 transfer = 0, size = 0;
    std::vector<std::string> queue;
    jobStart("", 0);
    for (size_t i = 0; i < names.size(); i++) {
        padUpdate(&pad);
        if (!appletMainLoop()) return Asked::Quit;
        if (padGetButtonsDown(&pad) & HidNpadButton_B) return Asked::Back;
        frame("Install options");
        at(7, 4); say("Reading the packages...");
        at(42, 4); say("B - cancel");
        consoleUpdate(NULL);
        FILE* f = open(i);
        addSizes(f, transfer, size);
        if (f) fclose(f);
        if (job.cancelled) return Asked::Back;
        if (job.lost) {
            for (const auto& name : names) results.push_back({name, "The connection was lost."});
            return Asked::Start;
        }
        queue.push_back(std::to_string(i));
    }
    InstallOptions options = {settings[INSTALL_TO].value};
    Asked asked = askInstall(pad, transfer, size, names, options);
    if (asked != Asked::Start) return asked;
    setTarget(options.to);
    if (options.dark) screenOff();
    appletLockExit();
    appletSetMediaPlaybackState(true);
    results = runQueue(queue, [&](const std::string& i) { jobStart("Installing", 0); return run(std::stoi(i)); });
    appletSetMediaPlaybackState(false);
    appletUnlockExit();
    screenOn();
    bool good = true;
    for (auto& r : results) {
        r.first = names[std::stoi(r.first)];
        good = good && r.second == "Installed.";
    }
    return options.leave && good ? Asked::Quit : Asked::Start;
}

// Lists how each install went. Returns false when the user asked to quit the app.
static bool showResults(PadState& pad, const Results& results) {
    int top = 0, count = results.size();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) return false;
        if (k & HidNpadButton_B) break;
        if (k & HidNpadButton_AnyDown) top = std::max(0, std::min(top + 1, count - 16));
        if (k & HidNpadButton_AnyUp) top = std::max(0, top - 1);
        frame("Install");
        for (int i = top; i < count && i < top + 16; i++) {
            at(7 + (i - top) * 2, 4); printf("%.74s", glyphs(results[i].first).c_str());
            at(8 + (i - top) * 2, 6); printResult(results[i].second, 72);
        }
        at(42, 4); say("B - back, up / down - scroll");
        consoleUpdate(NULL);
    }
    return true;
}

// Installs packages from the SD card. Returns false when the user asked to quit the app.
static bool runInstall(PadState& pad, const std::vector<std::string>& paths) {
    std::vector<std::string> names;
    for (const auto& p : paths) names.push_back(p.substr(p.rfind('/') + 1));
    Results results;
    Asked asked = installAll(pad, names, [&](size_t i) { return fopen(paths[i].c_str(), "rb"); },
                             [&](size_t i) { return installPicked(paths[i]); }, results);
    return asked == Asked::Start ? showResults(pad, results) : asked == Asked::Back;
}
