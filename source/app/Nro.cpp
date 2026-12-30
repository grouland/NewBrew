#include <app/Nro.hpp>

#include <cstdio>
#include <cstring>
#include <memory>

#include <switch.h>

namespace pinx::app {
namespace {

constexpr u64 kMaxIcon = 4 * 1024 * 1024;

struct Closer { void operator()(FILE *f) const { std::fclose(f); } };
using File = std::unique_ptr<FILE, Closer>;

bool ReadAt(FILE *f, u64 at, void *out, std::size_t size) {
    return fseeko(f, static_cast<off_t>(at), SEEK_SET) == 0 && std::fread(out, 1, size, f) == size;
}

// The name, the author and the icon come after the program. |base| is where.
File Open(const std::string &path, u64 &base, NroAssetHeader &assets) {
    File f(std::fopen(path.c_str(), "rb"));
    NroHeader head{};
    if(!f || !ReadAt(f.get(), sizeof(NroStart), &head, sizeof(head)) || head.magic != NROHEADER_MAGIC) return nullptr;
    base = head.size;
    if(!ReadAt(f.get(), base, &assets, sizeof(assets)) || assets.magic != NROASSETHEADER_MAGIC) assets = {};
    return f;
}

std::string Bounded(const char *s, std::size_t max) { return std::string(s, strnlen(s, max)); }

}

bool ReadNro(const std::string &path, NroInfo &out) {
    u64 base = 0;
    NroAssetHeader assets{};
    const File f = Open(path, base, assets);
    if(!f) return false;
    out = {};
    out.icon = assets.icon.size > 0 && assets.icon.size <= kMaxIcon;
    const auto nacp = std::make_unique<NacpStruct>();
    if(assets.nacp.size < sizeof(NacpStruct) || !ReadAt(f.get(), base + assets.nacp.offset, nacp.get(), sizeof(NacpStruct))) return true;
    NacpLanguageEntry *lang = nullptr;
    if(R_SUCCEEDED(nacpGetLanguageEntry(nacp.get(), &lang)) && lang) {
        out.name   = Bounded(lang->name, sizeof(lang->name));
        out.author = Bounded(lang->author, sizeof(lang->author));
    }
    out.version = Bounded(nacp->display_version, sizeof(nacp->display_version));
    return true;
}

bool WholeNro(const std::string &path) {
    u64 base = 0;
    NroAssetHeader assets{};
    const File f = Open(path, base, assets);
    if(!f || fseeko(f.get(), 0, SEEK_END) != 0) return false;
    const u64 size = static_cast<u64>(ftello(f.get()));
    if(base > size) return false;
    for(const auto &part : {assets.icon, assets.nacp, assets.romfs})
        if(part.offset > size - base || part.size > size - base - part.offset) return false;
    return true;
}

std::string ReadNroIcon(const std::string &path) {
    u64 base = 0;
    NroAssetHeader assets{};
    const File f = Open(path, base, assets);
    if(!f || assets.icon.size == 0 || assets.icon.size > kMaxIcon) return "";
    std::string out(static_cast<std::size_t>(assets.icon.size), '\0');
    return ReadAt(f.get(), base + assets.icon.offset, out.data(), out.size()) ? out : "";
}

std::string ReadNroNacp(const std::string &path) {
    u64 base = 0;
    NroAssetHeader assets{};
    const File f = Open(path, base, assets);
    std::string out(sizeof(NacpStruct), '\0');
    return f && assets.nacp.size >= out.size() && ReadAt(f.get(), base + assets.nacp.offset, out.data(), out.size()) ? out : "";
}

}
