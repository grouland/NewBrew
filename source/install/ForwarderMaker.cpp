#include <install/Forwarders.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <type_traits>

#include <app/Files.hpp>
#include <app/Nro.hpp>
#include <install/CryptoUtils.hpp>
#include <install/NcaStructs.hpp>
#include <install/NcmWrapper.hpp>
#include <install/ns_ext_ipc.h>

// A shortcut is a small title made here: a program that only opens an .nro (its source is
// in source/install/loader), what the HOME menu shows of it, and the list of both. How they
// are laid out was learned from sphaira and hacbrewpack.
namespace pinx::install {
namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint8_t kPlainSection = 1, kHashSha256 = 2, kHashIntegrity = 3, kTypeRomFs = 0, kTypePfs0 = 1;
constexpr std::uint8_t kNcaProgram = 0, kNcaMeta = 1, kNcaControl = 2;
constexpr std::size_t  kBlock = 0x4000;  // of the levels of hashes

struct NamedFile { std::string name; Bytes data; };

struct Nca {
    Bytes          data;
    NcmContentType type;
    std::uint8_t   hash[SHA256_HASH_SIZE] = {};
    NcmContentId   id{};
};

template <class T>
void Put(Bytes &out, const T &value) {
    static_assert(std::is_trivially_copyable_v<T>);
    const auto *p = reinterpret_cast<const std::uint8_t *>(&value);
    out.insert(out.end(), p, p + sizeof(value));
}
template <class T>
void PutAt(std::uint8_t *to, const T &value) { std::memcpy(to, &value, sizeof(value)); }
void Append(Bytes &out, const Bytes &more) { out.insert(out.end(), more.begin(), more.end()); }
void Align(Bytes &out, std::size_t to) { out.resize((out.size() + to - 1) / to * to); }

Bytes FromText(const std::string &s) { return Bytes(s.begin(), s.end()); }

bool ReadAll(const char *path, Bytes &out) {
    out = FromText(pinx::app::ReadWhole(path));
    return !out.empty();
}

// The hash of each |block| of |data|.
Bytes HashBlocks(const Bytes &data, std::size_t block) {
    Bytes out;
    for(std::size_t at = 0; at < data.size(); at += block) {
        out.resize(out.size() + SHA256_HASH_SIZE);
        sha256CalculateHash(&out[out.size() - SHA256_HASH_SIZE], &data[at], std::min(block, data.size() - at));
    }
    return out;
}

// ---- Folders inside an NCA -----------------------------------------------------------

Bytes MakePfs0(const std::vector<NamedFile> &files) {
    std::string names;
    Bytes table;
    std::uint64_t at = 0;
    for(const auto &f : files) {
        Put(table, Pfs0FileEntry{at, f.data.size(), static_cast<std::uint32_t>(names.size()), 0});
        names += f.name;
        names += '\0';
        at += f.data.size();
    }
    names.resize((names.size() + 0x1F) & ~std::size_t{0x1F});
    Bytes out;
    Put(out, Pfs0Header{kMagicPfs0, static_cast<std::uint32_t>(files.size()), static_cast<std::uint32_t>(names.size()), 0});
    Append(out, table);
    Append(out, FromText(names));
    for(const auto &f : files) Append(out, f.data);
    return out;
}

// All of the files in the root.
Bytes MakeRomFs(const std::vector<NamedFile> &files) {
    constexpr std::uint32_t kNone = 0xFFFFFFFF;
    constexpr std::size_t   kData = 0x200, kDirHashes = 3;
    std::vector<std::uint32_t> hashes(files.size() < 3 ? 3 : files.size() | 1, kNone);
    Bytes table, data;
    for(std::size_t i = 0; i < files.size(); ++i) {
        const auto &f = files[i];
        const auto at = static_cast<std::uint32_t>(table.size());
        std::uint32_t hash = 123456789;
        for(const char c : f.name) hash = ((hash >> 5) | (hash << 27)) ^ static_cast<std::uint8_t>(c);
        std::uint32_t &bucket = hashes[hash % hashes.size()];
        Align(data, 0x10);
        const std::size_t end = (sizeof(RomFsFile) + f.name.size() + 3) & ~std::size_t{3};
        Put(table, RomFsFile{0, i + 1 < files.size() ? static_cast<std::uint32_t>(at + end) : kNone, data.size(), f.data.size(), bucket, static_cast<std::uint32_t>(f.name.size())});
        Append(table, FromText(f.name));
        table.resize(at + end);
        bucket = at;
        Append(data, f.data);
    }
    Bytes dirs;  // only the root: its parent, the next one, its first folder and file, the next hash, its name
    for(const std::uint32_t v : {0u, kNone, kNone, files.empty() ? kNone : 0u, kNone, 0u}) Put(dirs, v);
    std::uint32_t dir_hashes[kDirHashes] = {kNone, kNone, kNone};
    dir_hashes[123456789 % kDirHashes] = 0;

    Align(data, 4);
    RomFsHeader h{};
    h.header_size    = sizeof(h);
    h.data           = kData;
    h.dir_hash       = kData + data.size();
    h.dir_hash_size  = sizeof(dir_hashes);
    h.dirs           = h.dir_hash + h.dir_hash_size;
    h.dirs_size      = dirs.size();
    h.file_hash      = h.dirs + h.dirs_size;
    h.file_hash_size = hashes.size() * sizeof(hashes[0]);
    h.files          = h.file_hash + h.file_hash_size;
    h.files_size     = table.size();
    Bytes out;
    Put(out, h);
    out.resize(kData);
    Append(out, data);
    Put(out, dir_hashes);
    Append(out, dirs);
    for(const auto v : hashes) Put(out, v);
    Append(out, table);
    return out;
}

// ---- The NCA itself --------------------------------------------------------------------

class NcaMaker {
    public:
        NcaMaker(std::uint64_t id, std::uint8_t type) : out_(sizeof(NcaHeader)) {
            head_.magic        = kMagicNca3;
            head_.content_type = type;
            head_.title_id     = id;
            head_.sdk_version  = 0x000C1100;
        }

        void AddPfs0(const std::vector<NamedFile> &files, std::uint32_t block) {
            const Bytes pfs0 = MakePfs0(files), hashes = HashBlocks(pfs0, block);
            Begin();
            Append(out_, hashes);
            Align(out_, kNcaSectorSize);
            std::uint8_t *s = Section(kTypePfs0, kHashSha256);
            sha256CalculateHash(s, hashes.data(), hashes.size());
            PutAt<std::uint32_t>(s + 0x20, block);
            PutAt<std::uint32_t>(s + 0x24, 2);
            PutAt<std::uint64_t>(s + 0x30, hashes.size());
            PutAt<std::uint64_t>(s + 0x38, out_.size() - start_);
            PutAt<std::uint64_t>(s + 0x40, pfs0.size());
            Append(out_, pfs0);
            End();
        }

        // Six levels: each has the hashes of the next, and the last is the files.
        void AddRomFs(const std::vector<NamedFile> &files) {
            Bytes level[6];
            level[5] = MakeRomFs(files);
            const std::uint64_t size = level[5].size();
            Align(level[5], kBlock);
            for(int i = 4; i >= 0; --i) {
                level[i] = HashBlocks(level[i + 1], kBlock);
                Align(level[i], kBlock);
            }
            Begin();
            std::uint8_t *s = Section(kTypeRomFs, kHashIntegrity);
            PutAt<std::uint32_t>(s, 0x43465649);  // "IVFC"
            PutAt<std::uint32_t>(s + 0x4, 0x20000);
            PutAt<std::uint32_t>(s + 0x8, SHA256_HASH_SIZE);
            PutAt<std::uint32_t>(s + 0xC, 7);
            for(int i = 0; i < 6; ++i) {
                PutAt<std::uint64_t>(s + 0x10 + 0x18 * i, out_.size() - start_);
                PutAt<std::uint64_t>(s + 0x18 + 0x18 * i, i == 5 ? size : level[i].size());
                PutAt<std::uint32_t>(s + 0x20 + 0x18 * i, 14);  // log2 of kBlock
                Append(out_, level[i]);
            }
            sha256CalculateHash(s + 0xC0, level[0].data(), level[0].size());
            End();
        }

        // Without a key it stays open, for an emulator.
        Nca Finish(NcmContentType type, const HeaderKey *key) {
            head_.nca_size = out_.size();
            if(key) EncryptNcaHeader(&head_, sizeof(head_), *key);
            std::memcpy(out_.data(), &head_, sizeof(head_));
            Nca nca{std::move(out_), type};
            sha256CalculateHash(nca.hash, nca.data.data(), nca.data.size());
            std::memcpy(&nca.id, nca.hash, sizeof(nca.id));
            return nca;
        }

    private:
        NcaHeader   head_{};
        Bytes       out_;
        std::size_t start_ = 0;
        int         n_ = 0;

        void Begin() { start_ = out_.size(); }
        std::uint8_t *Section(std::uint8_t type, std::uint8_t hash) {
            NcaFsHeader &s = head_.fs_headers[n_];
            s.version        = 2;
            s.partition_type = type;
            s.fs_type        = hash;
            s.crypt_type     = kPlainSection;
            return s.superblock_data;
        }
        void End() {
            Align(out_, kNcaSectorSize);
            auto &where = head_.section_entries[n_];
            where.media_start_offset = static_cast<std::uint32_t>(start_ / kNcaSectorSize);
            where.media_end_offset   = static_cast<std::uint32_t>(out_.size() / kNcaSectorSize);
            where._0x8[0] = 1;
            sha256CalculateHash(head_.section_hashes[n_], &head_.fs_headers[n_], sizeof(NcaFsHeader));
            ++n_;
        }
};

// ---- What goes in them -------------------------------------------------------------------

// The permissions of the program, for the ID of this shortcut.
bool PatchNpdm(Bytes &npdm, std::uint64_t id) {
    const auto u32At = [&](std::size_t at) { std::uint32_t v = 0; if(at + 4 <= npdm.size()) std::memcpy(&v, &npdm[at], 4); return v; };
    const std::size_t aci0 = u32At(0x70), acid = u32At(0x78);
    if(npdm.size() < 0x80 || u32At(0) != 0x4154454D || aci0 + 0x40 > npdm.size() || acid + 0x240 > npdm.size()) return false;  // "META"
    PutAt(&npdm[aci0 + 0x10], id);
    PutAt(&npdm[acid + 0x210], id);
    PutAt(&npdm[acid + 0x218], id);

    // From Atmosphère 1.8.0 on, with the system 19, the permission to debug, which loading an
    // .nro takes, is another bit.
    u64 version = 0;
    if(R_FAILED(splGetConfig(static_cast<SplConfigItem>(65000), &version)) || (version >> 40) < MAKEHOSVERSION(1, 8, 0)) return true;
    for(const auto &[at, size] : {std::pair<std::size_t, std::size_t>{aci0 + u32At(aci0 + 0x30), u32At(aci0 + 0x34)}, {acid + u32At(acid + 0x230), u32At(acid + 0x234)}}) {
        if(at + size > npdm.size()) return false;
        for(std::size_t i = at; i + 4 <= at + size; i += 4)
            if((u32At(i) & 0x1FFFF) == 0xFFFF) { PutAt<std::uint32_t>(&npdm[i], 1u << 19 | 0xFFFF); break; }
    }
    return true;
}

// What the HOME menu shows, and no saves, users nor questions before opening.
Bytes MakeNacp(const std::string &raw, const std::string &name, const std::string &author, std::uint64_t id) {
    NacpStruct n{};
    if(raw.size() >= sizeof(n)) std::memcpy(&n, raw.data(), sizeof(n));
    for(auto &lang : n.lang) {
        lang = {};
        std::memcpy(lang.name, name.data(), std::min(name.size(), sizeof(lang.name) - 1));
        std::memcpy(lang.author, author.data(), std::min(author.size(), sizeof(lang.author) - 1));
    }
    n.startup_user_account = n.user_account_switch_lock = 0;
    n.add_on_content_registration_type = 1;
    n.screenshot    = 0;
    n.video_capture = 2;
    n.logo_type     = 2;
    n.logo_handling = 0;
    n.data_loss_confirmation = 0;
    n.required_network_service_license_on_launch = 0;
    n.presence_group_id = n.save_data_owner_id = n.pseudo_device_id_seed = id;
    n.add_on_content_base_id = id ^ 0x1000;
    std::fill(std::begin(n.local_communication_id), std::end(n.local_communication_id), id);
    n.play_log_policy = n.play_log_query_capability = 0;
    n.user_account_save_data_size = n.user_account_save_data_journal_size = 0;
    n.device_save_data_size = n.device_save_data_journal_size = 0;
    n.user_account_save_data_size_max = n.user_account_save_data_journal_size_max = 0;
    n.device_save_data_size_max = n.device_save_data_journal_size_max = 0;
    Bytes out;
    Put(out, n);
    return out;
}

std::string HexOf(const NcmContentId &id) {
    std::string out;
    char two[3];
    for(const auto b : id.c) { std::snprintf(two, sizeof(two), "%02x", b); out += two; }
    return out;
}

Nca MakeList(std::uint64_t id, const std::vector<Nca> &ncas, const NcmApplicationMetaExtendedHeader &extended, NcmStorageId where, const HeaderKey *key) {
    PackagedContentMetaHeader h{};
    h.title_id             = id;
    h.type                 = NcmContentMetaType_Application;
    h.extended_header_size = sizeof(extended);
    h.content_count        = static_cast<std::uint16_t>(ncas.size());
    h.content_meta_count   = 1;
    h.storage_id           = static_cast<std::uint8_t>(where);
    Bytes cnmt;
    Put(cnmt, h);
    Put(cnmt, extended);
    for(const auto &nca : ncas) {
        NcmPackagedContentInfo info{};
        std::memcpy(info.hash, nca.hash, sizeof(info.hash));
        info.info.content_id   = nca.id;
        info.info.content_type = nca.type;
        ncmU64ToContentInfoSize(nca.data.size(), &info.info);
        Put(cnmt, info);
    }
    cnmt.resize(cnmt.size() + SHA256_HASH_SIZE);
    char name[48];
    std::snprintf(name, sizeof(name), "Application_%016llx.cnmt", static_cast<unsigned long long>(id));
    NcaMaker maker(id, kNcaMeta);
    maker.AddPfs0({{name, std::move(cnmt)}}, 0x1000);
    return maker.Finish(NcmContentType_Meta, key);
}

}

std::uint64_t ForwarderId(const std::string &nro) {
    const std::string path = nro.starts_with("sdmc:") ? nro.substr(5) : nro, both = path + path;
    std::uint64_t hash[SHA256_HASH_SIZE / 8];
    sha256CalculateHash(hash, both.data(), both.size());
    return 0x0500000000000000ULL | (hash[0] & 0x00FFFFFFFFFFF000ULL);
}

bool MakeForwarder(const std::string &nro, NcmStorageId where, const std::string &spare_icon, std::string &error) {
    pinx::app::NroInfo info;
    if(!pinx::app::ReadNro(nro, info)) { error = "not an .nro"; return false; }
    const std::string path = nro.starts_with("sdmc:") ? nro.substr(5) : nro;
    const std::uint64_t id = ForwarderId(nro);
    std::string icon = pinx::app::ReadNroIcon(nro);
    if(icon.empty()) icon = pinx::app::ReadNroIcon(spare_icon);
    if(icon.empty()) { error = "no icon"; return false; }
    if(info.name.empty()) { info.name = path.substr(path.find_last_of('/') + 1); info.name.resize(info.name.size() - 4); }

    std::vector<NamedFile> program(2);
    program[0].name = "main";
    program[1].name = "main.npdm";
    if(!ReadAll("romfs:/loader/main", program[0].data) || !ReadAll("romfs:/loader/main.npdm", program[1].data) || !PatchNpdm(program[1].data, id)) { error = "the loader is not in the app"; return false; }

    const bool console = CanInstall();
    HeaderKey key;
    if(console && !DeriveHeaderKey(key)) { error = "no key for the header"; return false; }
    const HeaderKey *with = console ? &key : nullptr;

    std::vector<Nca> ncas;
    {
        NcaMaker maker(id, kNcaProgram);
        maker.AddPfs0(program, 0x10000);
        // As hbmenu starts it: some find their files by the first argument.
        maker.AddRomFs({{"nextArgv", FromText("\"sdmc:" + path + "\"")}, {"nextNroPath", FromText(path)}});
        ncas.push_back(maker.Finish(NcmContentType_Program, with));
    }
    {
        NcaMaker maker(id, kNcaControl);
        maker.AddRomFs({{"control.nacp", MakeNacp(pinx::app::ReadNroNacp(nro), info.name, info.author, id)}, {"icon_AmericanEnglish.dat", FromText(icon)}});
        ncas.push_back(maker.Finish(NcmContentType_Control, with));
    }
    NcmApplicationMetaExtendedHeader extended{};
    extended.patch_id = id | 0x800;
    ncas.push_back(MakeList(id, ncas, extended, where, with));

    if(!console) {  // a package, which the emulator lists
        std::vector<NamedFile> files;
        for(auto &nca : ncas) files.push_back({HexOf(nca.id) + (nca.type == NcmContentType_Meta ? ".cnmt.nca" : ".nca"), std::move(nca.data)});
        const Bytes nsp = MakePfs0(files);
        std::error_code ec;
        std::filesystem::create_directories(kGamesFolder, ec);
        char name[32];
        std::snprintf(name, sizeof(name), "/%016llX.nsp", static_cast<unsigned long long>(id));
        if(pinx::app::WriteWhole(std::string(kGamesFolder) + name, std::string(nsp.begin(), nsp.end()))) return true;
        error = "could not write";
        return false;
    }

    // The one there was goes first: with the same files inside, erasing it later would take
    // the new ones along.
    nsDeleteApplicationCompletely(id);
    ContentStorage storage(where);
    if(!storage.IsOpen()) { error = storage.LastError(); return false; }
    std::size_t in = 0;
    bool ok = true;
    for(const auto &nca : ncas) {
        storage.DeletePlaceholder(nca.id);
        ok = storage.CreatePlaceholder(nca.id, nca.data.size()) && storage.WritePlaceholder(nca.id, 0, nca.data.data(), nca.data.size());
        storage.Delete(nca.id);
        ok = ok && storage.Register(nca.id, nca.id);
        if(!ok) { error = storage.LastError(); storage.DeletePlaceholder(nca.id); break; }
        ++in;
    }
    storage.KeepPlaceholder();
    NcmContentMetaKey meta{};
    meta.id           = id;
    meta.type         = NcmContentMetaType_Application;
    meta.install_type = NcmContentInstallType_Full;
    if(ok) {
        NcmContentMetaHeader h{};
        h.extended_header_size = sizeof(extended);
        h.content_count        = static_cast<u16>(ncas.size());
        h.content_meta_count   = 1;
        Bytes value;
        Put(value, h);
        Put(value, extended);
        for(const std::size_t i : {2, 0, 1}) {  // the list first
            NcmContentInfo info_of{};
            info_of.content_id   = ncas[i].id;
            info_of.content_type = ncas[i].type;
            ncmU64ToContentInfoSize(ncas[i].data.size(), &info_of);
            Put(value, info_of);
        }
        ContentMetaDatabase db(where);
        ok = db.IsOpen() && db.Set(meta, value.data(), value.size()) && db.Commit();
        if(!ok) error = db.LastError();
        if(ok && !PushApplicationRecord(id, where, meta, error)) {
            ok = false;
            if(db.Remove(meta)) db.Commit();
        }
    }
    if(!ok) {
        for(std::size_t i = 0; i < in; ++i) storage.Delete(ncas[i].id);
        return false;
    }
    nsInvalidateApplicationControlCache(id);  // the picture of the one before
    return true;
}

}
