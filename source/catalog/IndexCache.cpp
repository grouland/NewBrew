#include <catalog/IndexCache.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>
#include <sys/stat.h>

#include <switch.h>
#include <zstd.h>

#include <app/FolderLimit.hpp>

namespace pinx::catalog::index_cache {
namespace {

const std::string kFolder = "sdmc:/switch/NewBrew/stores";
constexpr const char *kMagic = "NBSTORE1", *kListMagic = "NBLIST1";
constexpr std::uint64_t kLimit = 64 * 1024 * 1024;
constexpr std::uint64_t kMaxBody = 96 * 1024 * 1024;  // what CatalogStore accepts from the network
constexpr std::uint64_t kMaxList = 128 * 1024 * 1024;

std::mutex g_mtx;  // two tabs may have the same store
app::FolderLimit g_limit(kFolder, kLimit);

std::string PathOf(const std::string &url, const std::string &user) {
    return kFolder + "/" + Digest(url + "\n" + user).substr(0, 24);
}

std::string ListOf(const std::string &path) { return path + ".list"; }

// |most|: of a file that is longer, only the beginning.
std::string ReadFile(const std::string &path, std::size_t most = kLimit) {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::string raw;
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if(f == nullptr) return raw;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::rewind(f);
    if(size > 0 && static_cast<std::uint64_t>(size) <= kLimit) {
        raw.resize(std::min(static_cast<std::size_t>(size), most));
        if(std::fread(raw.data(), 1, raw.size(), f) != raw.size()) raw.clear();
    }
    std::fclose(f);
    return raw;
}

// The file is one value per line, and after them the compressed index.
std::string OneLine(std::string s) {
    for(char &c : s) if(c == '\n' || c == '\r') c = ' ';
    return s;
}

// The first |n| lines, and where the rest begins; none when they are not all there.
std::vector<std::string> Lines(const std::string &raw, std::size_t n, std::size_t &at) {
    std::vector<std::string> out;
    at = 0;
    while(out.size() < n) {
        const std::size_t end = raw.find('\n', at);
        if(end == std::string::npos) return {};
        out.push_back(raw.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

// Without the body; |size| is its own.
std::optional<Saved> Head(const std::string &raw, std::uint64_t &size, std::size_t &at) {
    const auto head = Lines(raw, 7, at);
    if(head.empty() || head[0] != kMagic) return std::nullopt;
    size = std::strtoull(head[6].c_str(), nullptr, 10);
    if(size == 0 || size > kMaxBody) return std::nullopt;
    return Saved{"", head[1], head[2], head[3], head[4], std::strtoull(head[5].c_str(), nullptr, 10)};
}

// With |g_mtx| held.
bool Write(const std::string &path, const std::string &bytes) {
    const std::string temp = path + ".tmp";
    mkdir(kFolder.c_str(), 0777);
    std::FILE *f = std::fopen(temp.c_str(), "wb");
    if(f == nullptr) return false;
    bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    ok = std::fclose(f) == 0 && ok;
    // The one from before only goes away when the new one is whole.
    if(ok) std::remove(path.c_str());
    if(!ok || std::rename(temp.c_str(), path.c_str()) != 0) { std::remove(temp.c_str()); return false; }
    g_limit.Added(bytes.size());
    return true;
}

}

std::string Digest(const std::string &body) {
    std::uint8_t hash[SHA256_HASH_SIZE];
    sha256CalculateHash(hash, body.data(), body.size());
    std::string out;
    for(const auto b : hash) {
        char two[3];
        std::snprintf(two, sizeof(two), "%02x", b);
        out += two;
    }
    return out;
}

std::optional<Saved> Load(const std::string &url, const std::string &user) {
    const std::string raw = ReadFile(PathOf(url, user));
    std::size_t at = 0;
    std::uint64_t size = 0;
    auto out = Head(raw, size, at);
    if(!out) return out;
    out->body.resize(static_cast<std::size_t>(size));
    if(ZSTD_decompress(out->body.data(), out->body.size(), raw.data() + at, raw.size() - at) != out->body.size()) return std::nullopt;
    if(Digest(out->body) != out->digest) return std::nullopt;
    return out;
}

std::optional<List> LoadList(const std::string &url, const std::string &user, const std::string &stamp) {
    const std::string path = PathOf(url, user), raw = ReadFile(ListOf(path));
    std::size_t at = 0, end = 0;
    std::uint64_t size = 0;
    const auto head = Lines(raw, 4, at);
    if(head.empty() || head[0] != kListMagic || head[1] != stamp) return std::nullopt;
    auto index = Head(ReadFile(path, 16 * 1024), size, end);
    if(!index || index->digest != head[2]) return std::nullopt;
    size = std::strtoull(head[3].c_str(), nullptr, 10);
    if(size == 0 || size > kMaxList) return std::nullopt;
    List out{std::move(*index), std::string(static_cast<std::size_t>(size), '\0')};
    // zstd tells when they are not the bytes that were written.
    if(ZSTD_decompress(out.bytes.data(), out.bytes.size(), raw.data() + at, raw.size() - at) != out.bytes.size()) return std::nullopt;
    return out;
}

void SaveList(const std::string &url, const std::string &user, const std::string &stamp, const std::string &digest, std::string bytes) {
    if(bytes.empty() || bytes.size() > kMaxList || digest.empty()) return;
    std::string out = std::string(kListMagic) + "\n" + OneLine(stamp) + "\n" + digest + "\n" + std::to_string(bytes.size()) + "\n";
    const std::size_t head = out.size();
    out.resize(head + ZSTD_compressBound(bytes.size()));
    ZSTD_CCtx *zstd = ZSTD_createCCtx();
    if(zstd == nullptr) return;
    ZSTD_CCtx_setParameter(zstd, ZSTD_c_compressionLevel, 1);
    ZSTD_CCtx_setParameter(zstd, ZSTD_c_checksumFlag, 1);
    const std::size_t n = ZSTD_compress2(zstd, out.data() + head, out.size() - head, bytes.data(), bytes.size());
    ZSTD_freeCCtx(zstd);
    if(ZSTD_isError(n) || n > kLimit / 2) return;
    out.resize(head + n);
    std::lock_guard<std::mutex> lk(g_mtx);
    Write(ListOf(PathOf(url, user)), out);
}

std::string Pack(const Saved &index) {
    if(index.body.empty()) return "";
    std::string out = std::string(kMagic) + "\n" + OneLine(index.base_url) + "\n" + OneLine(index.etag) + "\n" + OneLine(index.last_modified) + "\n" +
                             index.digest + "\n" + std::to_string(index.time) + "\n" + std::to_string(index.body.size()) + "\n";
    const std::size_t head = out.size();
    out.resize(head + ZSTD_compressBound(index.body.size()));
    const std::size_t n = ZSTD_compress(out.data() + head, out.size() - head, index.body.data(), index.body.size(), 1);
    if(ZSTD_isError(n) || n > kLimit / 2) return "";
    out.resize(head + n);
    out.shrink_to_fit();
    return out;
}

void Save(const std::string &url, const std::string &user, const std::string &packed) {
    if(packed.empty()) return;
    const std::string path = PathOf(url, user);
    std::lock_guard<std::mutex> lk(g_mtx);
    std::remove(ListOf(path).c_str());  // of the index before this one
    Write(path, packed);
}

void Touch(const std::string &url, const std::string &user, std::uint64_t time) {
    const std::string path = PathOf(url, user);
    std::string raw = ReadFile(path, 16 * 1024);  // the lines before the index
    std::size_t at = 0, end = 0;
    for(int line = 0; line < 6; ++line) {
        at  = line == 0 ? 0 : end + 1;
        end = raw.find('\n', at);
        if(end == std::string::npos) return;
    }
    // The day is what is shown: not a write of the card on every start.
    if(time < std::strtoull(raw.c_str() + at, nullptr, 10) + 6 * 3600) return;
    raw = ReadFile(path);
    if(raw.size() < end) return;
    raw.replace(at, end - at, std::to_string(time));
    std::lock_guard<std::mutex> lk(g_mtx);
    Write(path, raw);
}

void Remove(const std::string &url, const std::string &user) {
    std::lock_guard<std::mutex> lk(g_mtx);
    const std::string path = PathOf(url, user);
    std::remove(path.c_str());
    std::remove(ListOf(path).c_str());
}

}
