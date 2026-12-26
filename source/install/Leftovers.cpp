#include <install/Leftovers.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <app/Files.hpp>
#include <install/NcmWrapper.hpp>

namespace pinx::install::leftovers {
namespace {

const std::string kPath = "sdmc:/switch/NewBrew/leftovers.txt";
std::mutex g_mtx;  // the queue and an installation may both come here

std::string Hex(const void *data, std::size_t size) {
    static constexpr char kDigits[] = "0123456789abcdef";
    const auto *p = static_cast<const std::uint8_t *>(data);
    std::string out;
    out.reserve(size * 2);
    for(std::size_t i = 0; i < size; ++i) { out += kDigits[p[i] >> 4]; out += kDigits[p[i] & 15]; }
    return out;
}

bool FromHex(const std::string &hex, void *data, std::size_t size) {
    if(hex.size() != size * 2 || hex.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    auto *p = static_cast<std::uint8_t *>(data);
    for(std::size_t i = 0; i < size; ++i) p[i] = static_cast<std::uint8_t>(digit(hex[2 * i]) << 4 | digit(hex[2 * i + 1]));
    return true;
}

std::string PackageOf(const std::string &url) {
    std::uint8_t hash[SHA256_HASH_SIZE];
    sha256CalculateHash(hash, url.data(), url.size());
    return Hex(hash, 12);
}

// One per line: "C storage content package", or "H" with where it stopped after that.
struct Line {
    bool held = false;
    NcmStorageId storage = NcmStorageId_SdCard;
    NcmContentId id{};
    std::string  package;
    Held         state;

    bool Is(NcmStorageId s, const NcmContentId &i, const std::string &p) const {
        return storage == s && package == p && std::memcmp(&id, &i, sizeof(i)) == 0;
    }
};

std::vector<Line> Read() {
    std::vector<Line> out;
    const std::string text = app::ReadWhole(kPath);
    for(std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        std::vector<std::string> words;
        for(std::size_t i = at; i < end;) {
            const std::size_t space = std::min(text.find(' ', i), end);
            words.push_back(text.substr(i, space - i));
            i = space + 1;
        }
        at = end + 1;
        Line l;
        if(words.size() < 4 || !FromHex(words[2], &l.id, sizeof(l.id))) continue;
        l.held    = words[0] == "H";
        l.storage = static_cast<NcmStorageId>(std::strtoul(words[1].c_str(), nullptr, 10));
        l.package = words[3];
        if(l.held) {
            if(words.size() < 7 || !FromHex(words[6], &l.state.sha, sizeof(l.state.sha))) continue;
            l.state.written = std::strtoull(words[4].c_str(), nullptr, 10);
            l.state.size    = std::strtoull(words[5].c_str(), nullptr, 10);
        }
        out.push_back(std::move(l));
    }
    return out;
}

void Write(const std::vector<Line> &lines) {
    std::string text;
    for(const auto &l : lines) {
        text += std::string(l.held ? "H " : "C ") + std::to_string(l.storage) + " " + Hex(&l.id, sizeof(l.id)) + " " + l.package;
        if(l.held) text += " " + std::to_string(l.state.written) + " " + std::to_string(l.state.size) + " " + Hex(&l.state.sha, sizeof(l.state.sha));
        text += "\n";
    }
    if(!text.empty()) { app::WriteWhole(kPath, text); return; }
    std::remove(kPath.c_str());
    std::remove((kPath + ".bak").c_str());
}

void Delete(const Line &l) {
    ContentStorage storage(l.storage);
    if(!storage.IsOpen()) return;
    if(l.held) storage.DropPlaceholder(l.id);
    else if(IsOrphan(l.storage, l.id)) storage.Delete(l.id);
}

}

void AddContent(NcmStorageId storage, const NcmContentId &id, const std::string &url) {
    std::lock_guard<std::mutex> lk(g_mtx);
    auto lines = Read();
    Line l;
    l.storage = storage;
    l.id      = id;
    l.package = PackageOf(url);
    if(std::any_of(lines.begin(), lines.end(), [&](const Line &o) { return !o.held && o.Is(storage, id, l.package); })) return;
    lines.push_back(std::move(l));
    Write(lines);
}

void Hold(NcmStorageId storage, const NcmContentId &id, const std::string &url, const Held &held) {
    std::lock_guard<std::mutex> lk(g_mtx);
    auto lines = Read();
    Line l;
    l.held    = true;
    l.storage = storage;
    l.id      = id;
    l.package = PackageOf(url);
    l.state   = held;
    // There is one placeholder of each content, whoever left it.
    std::erase_if(lines, [&](const Line &o) { return o.held && o.Is(storage, id, o.package); });
    lines.push_back(std::move(l));
    Write(lines);
}

std::optional<Held> Take(NcmStorageId storage, const NcmContentId &id, const std::string &url) {
    std::lock_guard<std::mutex> lk(g_mtx);
    auto lines = Read();
    std::optional<Held> out;
    const std::string package = PackageOf(url);
    const auto gone = std::erase_if(lines, [&](const Line &l) {
        if(!l.held || !l.Is(storage, id, l.package)) return false;
        if(l.package == package) out = l.state;
        return true;
    });
    if(gone > 0) Write(lines);
    return out;
}

std::uint64_t Reserved(NcmStorageId storage, const NcmContentId &id, const std::string &url) {
    std::lock_guard<std::mutex> lk(g_mtx);
    const std::string package = PackageOf(url);
    for(const auto &l : Read()) {
        if(!l.held || !l.Is(storage, id, package)) continue;
        ContentStorage console(storage);
        return console.HasPlaceholder(id, l.state.size) ? l.state.size : 0;
    }
    return 0;
}

std::uint64_t Kept(const std::string &url) {
    std::lock_guard<std::mutex> lk(g_mtx);
    const std::string package = PackageOf(url);
    std::uint64_t bytes = 0;
    for(const auto &l : Read()) {
        if(l.package != package) continue;
        ContentStorage console(l.storage);
        bytes += !l.held ? console.GetSize(l.id) : console.HasPlaceholder(l.id, l.state.size) ? l.state.written : 0;
    }
    return bytes;
}

void Settle(const std::string &url, NcmStorageId storage, const std::vector<NcmContentId> &used) {
    std::lock_guard<std::mutex> lk(g_mtx);
    auto lines = Read();
    const std::string package = PackageOf(url);
    const auto gone = std::erase_if(lines, [&](const Line &l) {
        if(l.package != package) return false;
        const bool in_use = !l.held && l.storage == storage &&
            std::any_of(used.begin(), used.end(), [&](const NcmContentId &id) { return std::memcmp(&id, &l.id, sizeof(id)) == 0; });
        if(!in_use) Delete(l);
        return true;
    });
    if(gone > 0) Write(lines);
}

void KeepOnly(const std::vector<std::string> &urls) {
    std::lock_guard<std::mutex> lk(g_mtx);
    auto lines = Read();
    if(lines.empty()) return;
    std::vector<std::string> packages;
    for(const auto &u : urls) packages.push_back(PackageOf(u));
    const auto wanted = [&](const Line &l) { return std::find(packages.begin(), packages.end(), l.package) != packages.end(); };
    std::vector<Line> kept;
    std::copy_if(lines.begin(), lines.end(), std::back_inserter(kept), wanted);
    if(kept.size() == lines.size()) return;
    for(const auto &l : lines) {
        // Two packages may bring the same content: it goes with the last one.
        const bool shared = std::any_of(kept.begin(), kept.end(), [&](const Line &k) { return k.held == l.held && k.Is(l.storage, l.id, k.package); });
        if(!wanted(l) && !shared) Delete(l);
    }
    Write(kept);
}

}
