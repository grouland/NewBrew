#include <install/Forwarders.hpp>

#include <algorithm>
#include <cstring>
#include <string_view>

#include <install/CryptoUtils.hpp>
#include <install/NcaStructs.hpp>

namespace pinx::install {
namespace {

constexpr std::uint8_t kProgram = 0, kRomFs = 0, kIntegrity = 3, kPlain = 1, kCtr = 3;  // in an NCA

struct RomFsHeader {
    std::uint64_t header_size, dir_hash, dir_hash_size, dirs, dirs_size, file_hash, file_hash_size, files, files_size, data;
};
struct RomFsFile {
    std::uint32_t parent, sibling;
    std::uint64_t offset, size;
    std::uint32_t next, name_size;
};
static_assert(sizeof(RomFsHeader) == 0x50 && sizeof(RomFsFile) == 0x20);

// The files of a program, inside its NCA.
struct RomFs {
    NcmContentStorage *storage;
    NcmContentId       id;
    std::uint64_t      start = 0;  // in the NCA
    bool               encrypted = false;
    std::uint8_t       key[0x10] = {}, counter[8] = {};

    bool Read(std::uint64_t at, void *out, std::size_t size) const {
        const std::uint64_t from = start + at, first = from & ~0xFULL;
        if(!encrypted) return R_SUCCEEDED(ncmContentStorageReadContentIdFile(storage, out, size, &id, static_cast<s64>(from)));
        std::vector<std::uint8_t> raw((from - first + size + 0xF) & ~0xFULL);
        if(R_FAILED(ncmContentStorageReadContentIdFile(storage, raw.data(), raw.size(), &id, static_cast<s64>(first)))) return false;
        std::uint8_t iv[0x10];
        const std::uint64_t block = __builtin_bswap64(first >> 4);
        std::memcpy(iv, counter, 8);
        std::memcpy(iv + 8, &block, 8);
        Aes128CtrContext ctx;
        aes128CtrContextCreate(&ctx, key, iv);
        aes128CtrCrypt(&ctx, raw.data(), raw.data(), raw.size());
        std::memcpy(out, raw.data() + (from - first), size);
        return true;
    }
};

// The file |name| in the root of |fs|; "" when it is not there.
std::string ReadFile(const RomFs &fs, std::string_view name) {
    constexpr std::uint64_t kMostNames = 64 * 1024;  // a shortcut has two or three files; a game may have thousands
    RomFsHeader h;
    if(!fs.Read(0, &h, sizeof(h)) || h.header_size != sizeof(h) || h.files_size > kMostNames) return "";
    std::vector<std::uint8_t> table(h.files_size);
    if(table.empty() || !fs.Read(h.files, table.data(), table.size())) return "";
    for(std::size_t at = 0; at + sizeof(RomFsFile) <= table.size();) {
        RomFsFile file;
        std::memcpy(&file, table.data() + at, sizeof(file));
        at += sizeof(file);
        if(file.name_size > table.size() - at) break;
        const std::string_view its(reinterpret_cast<const char *>(table.data() + at), file.name_size);
        at += (file.name_size + 3) & ~3u;
        if(file.parent != 0 || its != name) continue;
        std::string out(std::min<std::uint64_t>(file.size, FS_MAX_PATH + 8), '\0');
        return !out.empty() && fs.Read(h.data + file.offset, out.data(), out.size()) ? out : "";
    }
    return "";
}

// The .nro the program opens; "" when it is not a shortcut.
std::string Opens(NcmContentStorage *storage, const NcmContentId &id, const HeaderKey &key) {
    NcaHeader h;
    if(R_FAILED(ncmContentStorageReadContentIdFile(storage, &h, sizeof(h), &id, 0))) return "";
    DecryptNcaHeader(&h, sizeof(h), key);
    if(h.magic != kMagicNca3 || h.content_type != kProgram) return "";
    for(int i = 0; i < 4; ++i) {
        const NcaFsHeader &section = h.fs_headers[i];
        const NcaSectionEntry &where = h.section_entries[i];
        if(where.media_end_offset <= where.media_start_offset || section.partition_type != kRomFs || section.fs_type != kIntegrity) continue;
        if(section.crypt_type != kPlain && section.crypt_type != kCtr) continue;
        // The files are in the last of the six levels of hashes: 0x18 bytes each, after 0x10.
        std::uint64_t level = 0;
        std::memcpy(&level, section.superblock_data + 0x10 + 5 * 0x18, sizeof(level));
        RomFs fs{storage, id, static_cast<std::uint64_t>(where.media_start_offset) * kNcaSectorSize + level};
        if(section.crypt_type == kCtr) {
            // With a ticket: it came from the eShop.
            if(h.rights_id[0] != 0 || h.rights_id[1] != 0 || !DeriveSectionKey(h, fs.key)) continue;
            fs.encrypted = true;
            const std::uint64_t counter = __builtin_bswap64(section.section_ctr);
            std::memcpy(fs.counter, &counter, sizeof(counter));
        }
        if(auto path = ReadFile(fs, "nextNroPath"); !path.empty()) return path;
    }
    return "";
}

// "/switch/x.nro", from any of the ways it is written: in quotes, with or without the
// device. The card does not tell the case of the letters.
std::string Plain(std::string_view path) {
    path = path.substr(0, path.find_first_of(std::string_view("\r\n\0", 3)));
    while(!path.empty() && (path.front() == ' ' || path.front() == '"')) path.remove_prefix(1);
    while(!path.empty() && (path.back() == ' ' || path.back() == '"')) path.remove_suffix(1);
    std::string out(path);
    for(char &c : out) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if(out.starts_with("sdmc:")) out.erase(0, 5);
    return out;
}

}

std::vector<std::uint64_t> ForwardersOf(const std::string &nro) {
    std::vector<std::uint64_t> out;
    const std::string wanted = Plain(nro);
    HeaderKey key;
    if(wanted.empty() || !DeriveHeaderKey(key)) return out;
    for(const auto where : {NcmStorageId_SdCard, NcmStorageId_BuiltInUser}) {
        NcmContentMetaDatabase db;
        if(R_FAILED(ncmOpenContentMetaDatabase(&db, where))) continue;
        NcmContentStorage storage;
        if(R_SUCCEEDED(ncmOpenContentStorage(&storage, where))) {
            std::vector<NcmContentMetaKey> titles(256);
            s32 total = 0, count = 0;
            // All of them: their IDs start with 05 by custom, not always.
            const auto list = [&] {
                count = 0;
                return R_SUCCEEDED(ncmContentMetaDatabaseList(&db, &total, &count, titles.data(), static_cast<s32>(titles.size()), NcmContentMetaType_Application,
                                                              0, 0, UINT64_MAX, NcmContentInstallType_Full));
            };
            if(list() && total > static_cast<s32>(titles.size())) {
                titles.resize(static_cast<std::size_t>(total));
                list();
            }
            for(s32 i = 0; i < count; ++i) {
                NcmContentId program;
                if(std::find(out.begin(), out.end(), titles[i].id) != out.end()) continue;
                if(R_FAILED(ncmContentMetaDatabaseGetContentIdByType(&db, &program, &titles[i], NcmContentType_Program))) continue;
                if(Plain(Opens(&storage, program, key)) == wanted) out.push_back(titles[i].id);
            }
            ncmContentStorageClose(&storage);
        }
        ncmContentMetaDatabaseClose(&db);
    }
    return out;
}

Result RemoveForwarder(std::uint64_t id) { return nsDeleteApplicationCompletely(id); }

}
