#pragma once
// Turns an installed base game, update or add-on back into an NSP. Included by main.cpp after install.hpp.
// shortcut: common tickets only, a title with a personalized ticket is refused.

struct Piece {
    NcmContentId id = {};
    u64 size = 0;
    std::string blob;  // a ticket or certificate, when not a content file
};

struct NspView {
    std::string head;
    std::vector<Piece> pieces;
    u64 size = 0;
    NcmContentStorage cs = {};
    ~NspView() { ncmContentStorageClose(&cs); }

    // Fills out with exactly n bytes starting at offset.
    bool read(u64 offset, void* out, size_t n) {
        u8* to = (u8*)out;
        u64 start = 0;
        auto take = [&](u64 length, auto&& from) {
            u64 end = start + length;
            if (n && offset < end) {
                size_t part = std::min<u64>(n, end - offset);
                if (!from(offset - start, to, part)) return false;
                to += part, offset += part, n -= part;
            }
            start = end;
            return true;
        };
        bool ok = take(head.size(), [&](u64 at, u8* d, size_t len) { memcpy(d, head.data() + at, len); return true; });
        for (const Piece& p : pieces)
            ok = ok && take(p.size, [&](u64 at, u8* d, size_t len) {
                if (!p.blob.empty()) { memcpy(d, p.blob.data() + at, len); return true; }
                return R_SUCCEEDED(ncmContentStorageReadContentIdFile(&cs, d, len, &p.id, at));
            });
        return ok && !n;
    }
};

static bool commonTicket(const FsRightsId& rights, std::string& tik, std::string& cert) {
    Service es;
    if (R_FAILED(smGetService(&es, "es"))) return false;
    struct { u64 tik, cert; } size = {}, got = {};
    Result rc = serviceDispatchInOut(&es, 22, rights, size);
    if (R_SUCCEEDED(rc) && size.tik && size.tik <= TICKET_FILE_MAX && size.cert && size.cert <= TICKET_FILE_MAX) {
        tik.resize(size.tik), cert.resize(size.cert);
        rc = serviceDispatchInOut(&es, 23, rights, got,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out, SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
            .buffers = { { &tik[0], tik.size() }, { &cert[0], cert.size() } });
    } else if (R_SUCCEEDED(rc)) rc = 1;
    serviceClose(&es);
    return R_SUCCEEDED(rc);
}

// ncm must be initialized and stay so while the view is used. Returns an error or "".
static std::string buildNsp(const NcmContentMetaKey& key, NcmStorageId storage, NspView& view) {
    NcmContentMetaDatabase db = {};
    if (R_FAILED(ncmOpenContentStorage(&view.cs, storage)) || R_FAILED(ncmOpenContentMetaDatabase(&db, storage)))
        return "Cannot open the storage.";
    std::vector<NcmContentInfo> infos;
    NcmContentInfo batch[16];
    s32 n = 0;
    Result rc;
    while (R_SUCCEEDED(rc = ncmContentMetaDatabaseListContentInfo(&db, &n, batch, 16, &key, infos.size())) && n > 0)
        infos.insert(infos.end(), batch, batch + n);
    ncmContentMetaDatabaseClose(&db);
    if (R_FAILED(rc) || infos.empty()) return "Cannot list the content files.";

    std::vector<std::pair<std::string, uint64_t>> names;
    std::map<std::string, FsRightsId> rights;
    for (const NcmContentInfo& info : infos) {
        if (info.content_type == NcmContentType_DeltaFragment) continue;
        Piece p;
        p.id = info.content_id;
        ncmContentInfoSizeToU64(&info, &p.size);
        bool has = false;
        if (R_FAILED(ncmContentStorageHas(&view.cs, &has, &p.id)) || !has) return "A content file is missing.";
        NcmRightsId r = {};
        if (R_FAILED(ncmContentStorageGetRightsIdFromContentId(&view.cs, &r, &p.id, FsContentAttributes_All)))
            return "Cannot tell how a content file is encrypted.";
        static const u8 none[16] = {};
        if (memcmp(r.rights_id.c, none, 16)) rights[rightsHex(r.rights_id)] = r.rights_id;
        names.push_back({hexId(p.id) + (info.content_type == NcmContentType_Meta ? ".cnmt.nca" : ".nca"), p.size});
        view.pieces.push_back(p);
    }
    for (const auto& [hex, id] : rights) {
        Piece tik, cert;
        if (!commonTicket(id, tik.blob, cert.blob)) return "This title needs a personalized ticket, which is not supported.";
        tik.size = tik.blob.size(), cert.size = cert.blob.size();
        names.push_back({hex + ".tik", tik.size});
        names.push_back({hex + ".cert", cert.size});
        view.pieces.push_back(tik);
        view.pieces.push_back(cert);
    }
    view.head = pfs0Header(names);
    view.size = view.head.size();
    for (const Piece& p : view.pieces) view.size += p.size;
    return "";
}

static std::string dumpName(const std::string& game, u64 id, u32 version, u8 type) {
    char tail[64];
    snprintf(tail, sizeof tail, " [%016lX][v%u][%s].nsp", id, version,
             type == NcmContentMetaType_Patch ? "UPD" : type == NcmContentMetaType_AddOnContent ? "DLC" : "BASE");
    return safeName(game) + tail;
}

// DumpsFolder from dbi.config, or Shelf's own. Ends in '/'.
static std::string dumpsFolder() {
    std::string text;
    if (FILE* f = fopen("sdmc:/switch/DBI/dbi.config", "r")) {
        text.resize(0x4000);
        text.resize(fread(&text[0], 1, text.size(), f));
        fclose(f);
    }
    std::string dir = iniValue(text, "DumpsFolder");
    if (dir.empty()) dir = "sdmc:/shelf/dumps";
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    return dir + "/";
}

static void makeFolders(const std::string& dir) {
    for (size_t at = dir.find('/', 6); at != std::string::npos; at = dir.find('/', at + 1))
        mkdir(dir.substr(0, at).c_str(), 0777);
}

// Copies a byte range reader to a new SD file, which only gets its name when it is whole.
static std::string saveStream(const std::string& path, u64 size, const RangeRead& read) {
    struct stat st;
    if (!stat(path.c_str(), &st)) return "That dump already exists.";
    s64 free = 0;
    if (R_FAILED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &free)) || (u64)free < size) return "Not enough free space on the SD card.";
    makeFolders(path);
    std::string partial = path + ".partial";
    remove(partial.c_str());
    fsdevDeleteDirectoryRecursively(partial.c_str());
    // Over 4 GB the console splits the file into a folder, which FAT32 cards need and installers read as one file.
    if (size >= 0xFFFF0000ULL
        && R_FAILED(fsFsCreateFile(fsdevGetDeviceFileSystem("sdmc"), partial.c_str() + 5, size, FsCreateOption_BigFile))) {
        fsdevDeleteDirectoryRecursively(partial.c_str());
        return "Cannot create the file.";
    }
    FILE* f = fopen(partial.c_str(), size >= 0xFFFF0000ULL ? "r+b" : "wb");
    if (!f) return "Cannot create the file.";
    static u8 buf[0x100000];
    std::string error;
    appletLockExit();
    appletSetMediaPlaybackState(true);
    jobStart("Dumping", size);
    for (u64 done = 0; error.empty() && done < size;) {
        size_t n = std::min<u64>(sizeof buf, size - done);
        if (!read(done, buf, n)) error = "Reading failed.";
        else if (fwrite(buf, 1, n, f) != n) error = "Writing failed.";
        done += n;
        if (error.empty() && !jobTick(n)) error = "Cancelled.";
    }
    if (fclose(f) && error.empty()) error = "Writing failed.";
    if (error.empty() && rename(partial.c_str(), path.c_str())) error = "Could not name the file.";
    if (!error.empty()) { remove(partial.c_str()); fsdevDeleteDirectoryRecursively(partial.c_str()); }
    appletSetMediaPlaybackState(false);
    appletUnlockExit();
    return error;
}

static std::string dumpPart(u64 app, const Part& part) {
    std::string game = gameName(app), error;
    NcmStorageId storage = part.where == "SD" ? NcmStorageId_SdCard : NcmStorageId_BuiltInUser;
    if (part.where != "SD" && part.where != "NAND") return "That part is not installed on this console.";
    ncmInitialize();
    {
        NspView view;
        NcmContentMetaKey key = keyOf({part.id, part.version, part.type, (u8)storage});
        error = buildNsp(key, storage, view);
        if (error.empty())
            error = saveStream(dumpsFolder() + asciiName(dumpName(game, part.id, part.version, part.type)), view.size,
                               [&](u64 at, void* out, size_t n) { return view.read(at, out, n); });
    }
    ncmExit();
    return error.empty() ? "Dumped to " + dumpsFolder().substr(5) : error;
}
