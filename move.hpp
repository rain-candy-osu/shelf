#pragma once
// Moves a title between SD and system memory. Included by main.cpp after install.hpp.
// The original is deleted only after the copy is verified and the title points at it.

// Hashes a registered content file. With `to` set, also copies it into that placeholder.
static std::string streamContent(NcmContentStorage& from, const NcmContentId& id, u64 size, u8 (&hash)[32],
                                 NcmContentStorage* to = nullptr, const NcmPlaceHolderId* ph = nullptr) {
    static u8 buf[0x100000];
    Sha256Context sha;
    sha256ContextCreate(&sha);
    for (u64 done = 0; done < size;) {
        size_t n = std::min<u64>(sizeof buf, size - done);
        if (R_FAILED(ncmContentStorageReadContentIdFile(&from, buf, n, &id, done))) return "Reading a content file failed.";
        if (to && R_FAILED(ncmContentStorageWritePlaceHolder(to, ph, done, buf, n))) return "Writing the copy failed.";
        sha256ContextUpdate(&sha, buf, n);
        done += n;
        if (!jobTick(n)) return "Cancelled. Nothing was changed.";
    }
    sha256ContextGetHash(&sha, hash);
    return "";
}

struct Moving {
    Meta meta;
    NcmContentMetaKey key;
    std::vector<u8> data;               // database entry, copied unchanged
    std::vector<NcmContentInfo> infos;  // the content files it names
};

static std::string moveParts(u64 app, NcmStorageId from, NcmStorageId to, NcmContentStorage& src, NcmContentStorage& dst,
                             NcmContentMetaDatabase& srcDb, NcmContentMetaDatabase& dstDb) {
    std::vector<Meta> now;
    if (!readRecord(app, now) || now.empty()) return "Cannot read what is installed.";

    std::vector<Moving> parts;
    u64 total = 0;
    for (const Meta& m : now) {
        if (m.storage == to) continue;
        if (m.storage != from) return "Part of this title is on a game card, so it cannot be moved.";
        Moving p = {};
        p.meta = m;
        if (R_FAILED(ncmContentMetaDatabaseGetLatestContentMetaKey(&srcDb, &p.key, m.id)) || p.key.version != m.version)
            return "The database does not match the title record.";
        bool exists = true;
        if (R_FAILED(ncmContentMetaDatabaseHas(&dstDb, &exists, &p.key)) || exists)
            return "The destination already has an entry for this title.";
        p.data.resize(0x20000);
        u64 got = 0;
        if (R_FAILED(ncmContentMetaDatabaseGet(&srcDb, &p.key, &got, p.data.data(), p.data.size())) || got > p.data.size())
            return "Cannot read the database entry.";
        p.data.resize(got);
        NcmContentInfo batch[16];
        s32 n = 0, start = 0;
        Result rc;
        while (R_SUCCEEDED(rc = ncmContentMetaDatabaseListContentInfo(&srcDb, &n, batch, 16, &p.key, start)) && n > 0) {
            for (int i = 0; i < n; i++) {
                bool has = false;
                if (R_FAILED(ncmContentStorageHas(&src, &has, &batch[i].content_id))) return "Cannot check a content file.";
                if (!has && batch[i].content_type == NcmContentType_DeltaFragment) continue;  // often not installed
                if (!has) return "A content file is missing. The title may be damaged.";
                u64 size = 0;
                ncmContentInfoSizeToU64(&batch[i], &size);
                total += size;
                p.infos.push_back(batch[i]);
            }
            start += n;
        }
        if (R_FAILED(rc)) return "Cannot list the content files.";
        parts.push_back(p);
    }
    if (parts.empty()) return "It is already there.";
    s64 free = 0;
    if (R_FAILED(nsGetFreeSpaceSize(to, &free)) || (u64)free < total) return "Not enough free space at the destination.";

    jobStart("Moving (copy, then verify)", total * 2);
    std::vector<NcmContentId> added;
    size_t stored = 0;
    auto undo = [&](const std::string& why) {
        for (size_t i = 0; i < stored; i++) ncmContentMetaDatabaseRemove(&dstDb, &parts[i].key);
        ncmContentMetaDatabaseCommit(&dstDb);
        for (const auto& id : added) ncmContentStorageDelete(&dst, &id);
        return why;
    };

    for (const Moving& p : parts)
        for (const NcmContentInfo& info : p.infos) {
            u64 size = 0;
            ncmContentInfoSizeToU64(&info, &size);
            u8 before[32], after[32];
            bool has = false;
            if (R_FAILED(ncmContentStorageHas(&dst, &has, &info.content_id))) return undo("Cannot check the destination.");
            std::string error;
            if (has) {  // left there earlier: not ours to remove, but it must still match
                error = streamContent(src, info.content_id, size, before);
            } else {
                NcmPlaceHolderId ph;
                if (R_FAILED(ncmContentStorageGeneratePlaceHolderId(&dst, &ph))
                    || R_FAILED(ncmContentStorageCreatePlaceHolder(&dst, &info.content_id, &ph, size)))
                    return undo("Cannot create a placeholder.");
                error = streamContent(src, info.content_id, size, before, &dst, &ph);
                if (error.empty() && R_FAILED(ncmContentStorageRegister(&dst, &info.content_id, &ph)))
                    error = "Cannot register the copy.";
                if (!error.empty()) ncmContentStorageDeletePlaceHolder(&dst, &ph);
                else added.push_back(info.content_id);
            }
            if (error.empty()) error = streamContent(dst, info.content_id, size, after);  // read the copy back
            if (error.empty() && memcmp(before, after, 32)) error = "The copy does not match the original.";
            if (!error.empty()) return undo(error);
        }

    frame("Moving");
    at(7, 4); printf("Switching over. This step cannot be cancelled.");
    consoleUpdate(NULL);
    for (Moving& p : parts) {
        if (R_FAILED(ncmContentMetaDatabaseSet(&dstDb, &p.key, p.data.data(), p.data.size())))
            return undo("Cannot write the database.");
        stored++;
    }
    if (R_FAILED(ncmContentMetaDatabaseCommit(&dstDb))) return undo("Cannot save the database.");

    std::vector<Meta> next = now;
    for (Meta& m : next) m.storage = to;
    if (!writeRecord(app, next, true)) {
        // Keep both copies unless the old record is definitely back.
        if (writeRecord(app, now, true)) return undo("Could not switch over. The title has not moved.");
        return "Could not update the title record. Both copies were kept.";
    }

    for (const Moving& p : parts) removeOld(src, srcDb, p.meta);
    return "Moved.";
}

static std::string moveTitle(u64 app, NcmStorageId to) {
    u64 self = 0;
    svcGetInfo(&self, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    if (self == app) return "Shelf is running through this title. Open it another way first.";

    NcmStorageId from = to == NcmStorageId_SdCard ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
    NcmContentStorage src = {}, dst = {};
    NcmContentMetaDatabase srcDb = {}, dstDb = {};
    std::string status = "Cannot open the storage.";
    ncmInitialize();
    if (R_SUCCEEDED(ncmOpenContentStorage(&src, from)) && R_SUCCEEDED(ncmOpenContentStorage(&dst, to))
        && R_SUCCEEDED(ncmOpenContentMetaDatabase(&srcDb, from)) && R_SUCCEEDED(ncmOpenContentMetaDatabase(&dstDb, to)))
        status = moveParts(app, from, to, src, dst, srcDb, dstDb);
    ncmContentStorageClose(&src);
    ncmContentStorageClose(&dst);
    ncmContentMetaDatabaseClose(&srcDb);
    ncmContentMetaDatabaseClose(&dstDb);
    ncmExit();
    return status;
}
