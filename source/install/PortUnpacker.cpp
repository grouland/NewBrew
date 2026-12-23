#include <install/PortUnpacker.hpp>

#include <install/ArchiveInstaller.hpp>
#include <install/NcaStructs.hpp>
#include <download/FsGuard.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>

#include <switch.h>

namespace pinx::install {
namespace {

constexpr std::size_t   kChunk       = 1024 * 1024;
constexpr std::uint64_t kSearch      = 64ull * 1024 * 1024;   // hashes come before the RomFS
constexpr std::uint64_t kMaxTable    = 32ull * 1024 * 1024;
constexpr std::uint64_t kMaxShortcut = 64ull * 1024 * 1024;
constexpr std::uint64_t kMargin      = 64ull * 1024 * 1024;
constexpr std::uint32_t kNone        = 0xFFFFFFFF;

// Reads the NCA as it was before being encrypted.
class PlainNca {
    public:
        PlainNca(std::FILE *f, std::uint64_t base, const std::vector<NczSectionEntry> &sections)
            : f_(f), base_(base), sections_(sections) {}

        bool Read(std::uint64_t at, void *to, std::size_t size) {
            auto *out = static_cast<std::uint8_t *>(to);
            while(size > 0) {
                const auto s = std::find_if(sections_.begin(), sections_.end(), [&](const NczSectionEntry &e) {
                    return at >= e.offset && at - e.offset < e.size;
                });
                if(s == sections_.end()) return false;
                const std::size_t skip = at % 16;
                std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(size, s->offset + s->size - at));
                if(s->crypto_type >= 3 && skip != 0) {
                    // The cipher works in blocks of 16: this one is read whole.
                    std::uint8_t block[16];
                    if(at - skip < s->offset || !Raw(at - skip, block, 16)) return false;
                    Crypt(*s, at - skip, block, 16);
                    n = std::min(n, 16 - skip);
                    std::memcpy(out, block + skip, n);
                } else {
                    if(!Raw(at, out, n)) return false;
                    if(s->crypto_type >= 3) Crypt(*s, at, out, n);
                }
                at += n;
                out += n;
                size -= n;
            }
            return true;
        }

    private:
        bool Raw(std::uint64_t at, void *to, std::size_t n) {
            return std::fseek(f_, static_cast<long>(base_ + at), SEEK_SET) == 0 && std::fread(to, 1, n, f_) == n;
        }
        static void Crypt(const NczSectionEntry &s, std::uint64_t at, std::uint8_t *data, std::size_t n) {
            std::uint8_t counter[16];
            std::memcpy(counter, s.crypto_counter, 8);
            const std::uint64_t block = __builtin_bswap64(at >> 4);
            std::memcpy(counter + 8, &block, 8);
            Aes128CtrContext ctx;
            aes128CtrContextCreate(&ctx, s.crypto_key, counter);
            aes128CtrCrypt(&ctx, data, data, n);
        }

        std::FILE *f_;
        std::uint64_t base_;
        const std::vector<NczSectionEntry> &sections_;
};

struct RomFsHeader {
    std::uint64_t header_size;
    std::uint64_t dir_hash_offset, dir_hash_size, dir_offset, dir_size;
    std::uint64_t file_hash_offset, file_hash_size, file_offset, file_size;
    std::uint64_t data_offset;

    bool Valid() const {
        return header_size == sizeof(RomFsHeader) && data_offset == 0x200 &&
               dir_offset == dir_hash_offset + dir_hash_size && file_hash_offset == dir_offset + dir_size &&
               file_offset == file_hash_offset + file_hash_size &&
               dir_size >= 24 && dir_size <= kMaxTable && file_size > 0 && file_size <= kMaxTable;
    }
};
static_assert(sizeof(RomFsHeader) == 0x50);

struct PortFile {
    std::string   path;  // "switch/game/game.nro"
    std::uint64_t at, size;
};

// The start of the RomFS is written in the header of the NCA, which only the
// console keys open, so it is looked for. 0 when there is none.
std::uint64_t FindRomFs(PlainNca &nca, const std::vector<NczSectionEntry> &sections, RomFsHeader &h, const std::function<bool()> &stop) {
    std::vector<std::uint8_t> buf(kChunk);
    for(const auto &s : sections) {
        // From a header of 0x200 on, all of it is aligned to that.
        std::uint64_t at = (s.offset + 0x1FF) & ~0x1FFull;
        const std::uint64_t end = s.offset + std::min(s.size, kSearch);
        while(at + sizeof(h) <= end) {
            if(stop && stop()) return 0;
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), end - at));
            if(!nca.Read(at, buf.data(), n)) break;
            for(std::size_t i = 0; i + sizeof(h) <= n; i += 0x200) {
                std::memcpy(&h, buf.data() + i, sizeof(h));
                if(h.Valid() && h.file_offset + h.file_size <= s.offset + s.size - (at + i)) return at + i;
            }
            at += n;
        }
    }
    return 0;
}

// Lists the RomFS. False if it makes no sense.
bool ListFiles(PlainNca &nca, std::uint64_t romfs, const RomFsHeader &h, std::vector<PortFile> &out) {
    std::vector<std::uint8_t> dirs(static_cast<std::size_t>(h.dir_size)), files(static_cast<std::size_t>(h.file_size));
    if(!nca.Read(romfs + h.dir_offset, dirs.data(), dirs.size()) || !nca.Read(romfs + h.file_offset, files.data(), files.size())) return false;

    const auto u32 = [](const std::vector<std::uint8_t> &t, std::size_t at) { std::uint32_t v; std::memcpy(&v, t.data() + at, 4); return v; };
    const auto u64 = [](const std::vector<std::uint8_t> &t, std::size_t at) { std::uint64_t v; std::memcpy(&v, t.data() + at, 8); return v; };
    // A name of |length| at the end of a record with |fixed| bytes before it.
    const auto name = [&](const std::vector<std::uint8_t> &t, std::uint32_t at, std::size_t fixed, std::string &to) {
        if(static_cast<std::uint64_t>(at) + fixed > t.size()) return false;
        const std::uint32_t length = u32(t, at + fixed - 4);
        if(length > t.size() - at - fixed) return false;
        to.assign(reinterpret_cast<const char *>(t.data()) + at + fixed, length);
        return true;
    };

    std::vector<std::pair<std::uint32_t, std::string>> pending{{0, ""}};
    std::size_t left = (dirs.size() / 24 + files.size() / 32) + 1;  // against a loop in the table
    while(!pending.empty()) {
        const auto [dir, path] = pending.back();
        pending.pop_back();
        std::string part;
        if(!name(dirs, dir, 24, part)) return false;
        for(std::uint32_t f = u32(dirs, dir + 12); f != kNone; f = u32(files, f + 4)) {
            if(left-- == 0 || !name(files, f, 32, part)) return false;
            PortFile file{path + part, u64(files, f + 8), u64(files, f + 16)};
            if(file.at > h.dir_hash_offset || file.size > h.dir_hash_offset - file.at) return false;
            file.at += romfs + h.data_offset;
            out.push_back(std::move(file));
        }
        for(std::uint32_t d = u32(dirs, dir + 8); d != kNone; d = u32(dirs, d + 4)) {
            if(left-- == 0 || !name(dirs, d, 24, part)) return false;
            pending.emplace_back(d, path + part + "/");
        }
    }
    return true;
}

// A complete package: it has its CNMT, and every NCA matches its name, which is
// the start of its SHA-256.
bool ValidPackage(const std::vector<std::uint8_t> &p) {
    Pfs0Header h;
    if(p.size() < sizeof(h)) return false;
    std::memcpy(&h, p.data(), sizeof(h));
    const std::uint64_t names = sizeof(h) + static_cast<std::uint64_t>(h.file_count) * sizeof(Pfs0FileEntry), data = names + h.string_table_size;
    if(h.magic != kMagicPfs0 || h.file_count == 0 || h.file_count > 1024 || data > p.size()) return false;
    bool cnmt = false, program = false;
    for(std::uint32_t i = 0; i < h.file_count; ++i) {
        Pfs0FileEntry e;
        std::memcpy(&e, p.data() + sizeof(h) + i * sizeof(e), sizeof(e));
        if(e.string_table_offset >= h.string_table_size || e.data_offset > p.size() - data || e.file_size > p.size() - data - e.data_offset) return false;
        const char *text = reinterpret_cast<const char *>(p.data()) + names + e.string_table_offset;
        const std::string name(text, strnlen(text, h.string_table_size - e.string_table_offset));
        if(name.size() < 36 || name.substr(name.size() - 4) != ".nca") continue;
        std::uint8_t digest[SHA256_HASH_SIZE];
        sha256CalculateHash(digest, p.data() + data + e.data_offset, e.file_size);
        char hex[33];
        for(int k = 0; k < 16; ++k) std::snprintf(hex + 2 * k, 3, "%02x", digest[k]);
        for(int k = 0; k < 32; ++k) if(std::tolower(static_cast<unsigned char>(name[k])) != hex[k]) return false;
        (name.size() > 9 && name.substr(name.size() - 9) == ".cnmt.nca" ? cnmt : program) = true;
    }
    return cnmt && program;
}

}

PortResult UnpackPort(const std::string &package, std::uint64_t nca_offset, const std::vector<NczSectionEntry> &sections,
                      const std::string &shortcut, const std::function<bool()> &stop, std::string &error) {
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> f(std::fopen(package.c_str(), "rb"), std::fclose);
    if(!f) return PortResult::NotAPort;
    PlainNca nca(f.get(), nca_offset, sections);

    RomFsHeader h{};
    std::vector<PortFile> files;
    const std::uint64_t romfs = FindRomFs(nca, sections, h, stop);
    if(stop && stop()) { error = "Canceled"; return PortResult::Failed; }
    if(romfs == 0 || !ListFiles(nca, romfs, h, files)) return PortResult::NotAPort;

    const auto forwarder = std::find_if(files.begin(), files.end(), [](const PortFile &e) { return e.path == "forwarder.nsp"; });
    if(forwarder == files.end() || forwarder->size > kMaxShortcut) return PortResult::NotAPort;
    std::vector<std::uint8_t> game(static_cast<std::size_t>(forwarder->size));
    if(!nca.Read(forwarder->at, game.data(), game.size()) || !ValidPackage(game)) return PortResult::NotAPort;

    std::uint64_t needed = 0;
    bool any = false;
    std::erase_if(files, [](const PortFile &e) { return e.path.rfind("switch/", 0) != 0; });
    for(const auto &e : files) {
        if(!SafePath(e.path)) { error = "unsafe path in the package: " + e.path; return PortResult::Failed; }
        needed += e.size;
        any = true;
    }
    if(!any) return PortResult::NotAPort;
    const std::uint64_t space = download::FreeBytes("sdmc:/");
    if(space > 0 && space < needed + kMargin) { error = "not enough free space on the SD card"; return PortResult::Failed; }

    // Straight to their names: there may be thousands, and until the shortcut is
    // there nothing uses them.
    std::vector<std::uint8_t> buf(kChunk);
    std::string folder;
    for(const auto &e : files) {
        if(ProtectedPath(e.path)) continue;
        const std::string to = "sdmc:/" + e.path, parent = to.substr(0, to.find_last_of('/'));
        if(parent != folder) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
            folder = parent;
        }
        std::FILE *out = std::fopen(to.c_str(), "wb");
        bool ok = out != nullptr;
        if(out) std::setvbuf(out, nullptr, _IONBF, 0);
        for(std::uint64_t at = 0; ok && at < e.size;) {
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), e.size - at));
            ok = !(stop && stop()) && nca.Read(e.at + at, buf.data(), n) && std::fwrite(buf.data(), 1, n, out) == n;
            at += n;
        }
        if(out && std::fclose(out) != 0) ok = false;
        if(!ok) std::remove(to.c_str());
        if(!ok) { error = stop && stop() ? "Canceled" : "could not write to the SD card"; return PortResult::Failed; }
    }
    f.reset();  // the shortcut takes the name of the package
    if(!PlaceFile(shortcut, game.size(), [&](const FileSink &write) { return write(game.data(), game.size()); })) {
        error = "could not write to the SD card";
        return PortResult::Failed;
    }
    return PortResult::Done;
}

}
