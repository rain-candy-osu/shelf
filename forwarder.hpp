#pragma once
// Puts NRO files on the Home Menu: builds a small title that starts the NRO, then installs it like any package.
// Included by main.cpp after install.hpp.
#include "nca.hpp"
#include "stream.hpp"

extern "C" const char hbl_nso[], hbl_nso_end[], hbl_npdm[], hbl_npdm_end[];

static u8 headerKey[0x20];

// The console works out the key itself from these public constants, the same ones Atmosphere uses.
static bool loadHeaderKey() {
    static const u8 kekSource[0x10] = {
    0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D, 0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A};
    static const u8 keySource[0x20] = {
    0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26, 0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0,
    0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D, 0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2};
    u8 kek[0x10];
    if (R_FAILED(splCryptoInitialize())) return false;
    bool ok = R_SUCCEEDED(splCryptoGenerateAesKek(kekSource, 0, 0, kek))
           && R_SUCCEEDED(splCryptoGenerateAesKey(kek, keySource, headerKey))
           && R_SUCCEEDED(splCryptoGenerateAesKey(kek, keySource + 0x10, headerKey + 0x10));
    splCryptoExit();
    return ok;
}

static const NcaTools consoleTools = {
    [](const void* data, size_t size) {
        std::array<u8, 32> out;
        sha256CalculateHash(out.data(), data, size);
        return out;
    },
    [](u8* header) {
        Aes128XtsContext aes;
        aes128XtsContextCreate(&aes, headerKey, headerKey + 0x10, true);
        for (int sector = 0; sector < 6; sector++) {
            aes128XtsContextResetSector(&aes, sector, true);
            aes128XtsEncrypt(&aes, header + sector * 0x200, header + sector * 0x200, 0x200);
        }
    }};

struct Forwarder { std::string name, package, error; };

static bool readAt(FILE* f, u64 at, void* out, size_t n) { return !fseeko(f, at, SEEK_SET) && fread(out, 1, n, f) == n; }

// The name, icon and other details an NRO carries behind its code.
static bool readAssets(const std::string& path, NacpStruct& nacp, std::string& icon) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    NroHeader nro;
    NroAssetHeader assets;
    bool ok = readAt(f, sizeof(NroStart), &nro, sizeof nro) && nro.magic == NROHEADER_MAGIC
           && readAt(f, nro.size, &assets, sizeof assets) && assets.magic == NROASSETHEADER_MAGIC
           && assets.nacp.size == sizeof nacp && assets.icon.size && assets.icon.size <= 0x20000;
    if (ok) {
        icon.resize(assets.icon.size);
        ok = readAt(f, nro.size + assets.nacp.offset, &nacp, sizeof nacp)
          && readAt(f, nro.size + assets.icon.offset, &icon[0], icon.size());
    }
    fclose(f);
    return ok;
}

static Forwarder makeForwarder(const std::string& path) {
    static NacpStruct nacp;
    Forwarder out = {path.substr(path.rfind('/') + 1), "", ""};
    std::string icon;
    out.error = "This file has no name or icon of its own.";
    if (!readAssets(path, nacp, icon)) return out;
    const NacpLanguageEntry* named = nullptr;
    for (const auto& l : nacp.lang) if (!named && l.name[0]) named = &l;
    if (!named) return out;
    NacpLanguageEntry entry = *named;
    entry.name[sizeof entry.name - 1] = entry.author[sizeof entry.author - 1] = 0;
    for (auto& l : nacp.lang) l = entry;
    out.name = entry.name;

    // From the path, so the same NRO always gets the same title.
    u64 title;
    auto hash = consoleTools.hash(("shelf:" + path).data(), path.size() + 6);
    memcpy(&title, hash.data(), sizeof title);
    title = 0x0500000000000000 | (title & 0x00FFFFFFFFFFE000);

    nacp.startup_user_account = 0;
    nacp.data_loss_confirmation = 0;
    nacp.required_network_service_license_on_launch = 0;
    nacp.logo_type = 2;
    nacp.logo_handling = 0;
    nacp.presence_group_id = nacp.save_data_owner_id = nacp.pseudo_device_id_seed = title;
    nacp.add_on_content_base_id = title + 0x1000;
    for (u64& id : nacp.local_communication_id) id = title;
    // Homebrew keeps its files on the SD card, so no save data.
    nacp.user_account_save_data_size = nacp.user_account_save_data_journal_size = 0;
    nacp.user_account_save_data_size_max = nacp.user_account_save_data_journal_size_max = 0;
    nacp.device_save_data_size = nacp.device_save_data_journal_size = 0;
    nacp.device_save_data_size_max = nacp.device_save_data_journal_size_max = 0;

    // The loader may only run as this title. shortcut: hbl.json's debug flag needs Atmosphere 1.8 or newer.
    std::string npdm(hbl_npdm, hbl_npdm_end);
    u32 aci0, acid;
    memcpy(&aci0, &npdm[0x70], 4);
    memcpy(&acid, &npdm[0x78], 4);
    putAt(npdm, aci0 + 0x10, title);
    putAt(npdm, acid + 0x210, title);
    putAt(npdm, acid + 0x218, title);

    std::string program = Nca(consoleTools)
        .addPfs0({{"main", std::string(hbl_nso, hbl_nso_end)}, {"main.npdm", npdm}}, 0x10000)
        .addRomfs({{"nextNroPath", path}, {"nextArgv", "\"" + path + "\""}}).finish(0, title);
    std::string control = Nca(consoleTools)
        .addRomfs({{"control.nacp", std::string((const char*)&nacp, sizeof nacp)}, {"icon_AmericanEnglish.dat", icon}}).finish(2, title);
    out.package = applicationPackage(consoleTools, title, program, control);
    out.error.clear();
    return out;
}

// Returns false when the user asked to quit the app.
static bool runForwarders(PadState& pad, const std::vector<std::string>& paths) {
    if (!loadHeaderKey()) {
        showNotice(pad, "Could not prepare the package.", "The console did not give the key for it.");
        return true;
    }
    std::vector<Forwarder> list;
    std::vector<std::string> names;
    for (const auto& p : paths) list.push_back(makeForwarder(p)), names.push_back(list.back().name);
    auto open = [&](size_t i) -> FILE* {
        const std::string& data = list[i].package;
        if (data.empty()) return nullptr;
        return openRange(data.size(), [&data](uint64_t at, void* out, size_t n) { return memcpy(out, &data[at], n) != nullptr; });
    };
    Results results;
    Asked asked = installAll(pad, names, open, [&](size_t i) { return list[i].error.empty() ? installStream(open(i)) : list[i].error; }, results);
    return asked == Asked::Start ? showResults(pad, results) : asked == Asked::Back;
}
