#include <ui/EntryPack.hpp>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <type_traits>
#include <utility>

namespace pinx::ui {
namespace {

// What Entry::family_region may point to.
constexpr std::string_view kRegions[] = {"", "US", "EU", "JP", "KR", "AS", "BR", "World"};

// The order of the bytes, the same to write and to read. Left out: |source|, |catalog| and
// |headers|, which are of the whole list, and |options|, |dlcs| and |updates|.
template <class E, class Visitor>
void Fields(E &e, Visitor &v) {
    v(e.name); v(e.url); v(e.icon_url); v(e.filename); v(e.format); v(e.version); v(e.sha256);
    v(e.storage_title); v(e.alternate_icon_url);
    v(e.description); v(e.notes); v(e.changes); v(e.publisher); v(e.region); v(e.genre); v(e.ported_from);
    v(e.size); v(e.title_id); v(e.release_date); v(e.score); v(e.score_platform);
    v(e.size_authoritative); v(e.is_installable); v(e.is_directory);
    v(e.name_from_filename); v(e.icon_is_fallback); v(e.genre_is_fallback);
    v(e.genres); v(e.key); v(e.hay); v(e.match_id); v(e.match_name); v(e.binary);
    v(e.family); v(e.family_publisher); v(e.family_edition); v(e.family_region);
}

struct Writer {
    std::string out;
    bool ok = true;

    template <class T> requires std::is_arithmetic_v<T>
    void operator()(T value) {
        char raw[sizeof(T)];
        std::memcpy(raw, &value, sizeof(T));
        out.append(raw, sizeof(T));
    }
    void operator()(const std::string &s) {
        (*this)(static_cast<std::uint32_t>(s.size()));
        out += s;
    }
    void operator()(const std::vector<std::string> &all) {
        (*this)(static_cast<std::uint32_t>(all.size()));
        for(const auto &s : all) (*this)(s);
    }
    void operator()(const std::string_view &region) {
        std::uint8_t at = 0;
        while(at < std::size(kRegions) && kRegions[at] != region) ++at;
        ok = ok && at < std::size(kRegions);
        (*this)(at);
    }
};

struct Reader {
    std::string_view left;
    bool ok = true;

    std::string_view Take(std::size_t n) {
        if(n > left.size()) { ok = false; left = {}; return {}; }
        const auto part = left.substr(0, n);
        left.remove_prefix(n);
        return part;
    }
    template <class T> requires std::is_arithmetic_v<T>
    void operator()(T &value) {
        const auto raw = Take(sizeof(T));
        if constexpr(std::is_same_v<T, bool>) value = !raw.empty() && raw[0] != 0;
        else if(!raw.empty()) std::memcpy(&value, raw.data(), sizeof(T));
        else value = 0;
    }
    // Each of what follows takes at least |least| bytes: a wrong number asks for no memory.
    std::uint32_t Count(std::size_t least) {
        std::uint32_t n = 0;
        (*this)(n);
        if(n > left.size() / least) { ok = false; n = 0; }
        return n;
    }
    void operator()(std::string &s) { s = Take(Count(1)); }
    void operator()(std::vector<std::string> &all) {
        all.resize(Count(4));
        for(auto &s : all) (*this)(s);
    }
    void operator()(std::string_view &region) {
        std::uint8_t at = 0;
        (*this)(at);
        ok = ok && at < std::size(kRegions);
        region = kRegions[ok ? at : 0];
    }
};

}

std::string PackEntries(const EntryList &list) {
    Writer w;
    w(list.message);
    // Almost always one for the whole index.
    std::vector<HeaderList> headers;
    for(const auto *all : {&list.folders, &list.files})
        for(const auto &e : *all)
            if(e->headers && (headers.empty() || headers.back() != e->headers) && std::find(headers.begin(), headers.end(), e->headers) == headers.end())
                headers.push_back(e->headers);
    w(static_cast<std::uint32_t>(headers.size()));
    for(const auto &h : headers) w(*h);
    for(const auto *all : {&list.folders, &list.files}) {
        w(static_cast<std::uint32_t>(all->size()));
        for(const auto &e : *all) {
            if(!e->options.empty() || !e->dlcs.empty() || !e->updates.empty()) return "";
            // 0 = none.
            w(static_cast<std::uint32_t>(e->headers ? std::find(headers.begin(), headers.end(), e->headers) - headers.begin() + 1 : 0));
            Fields(*e, w);
        }
    }
    return w.ok ? std::move(w.out) : "";
}

bool UnpackEntries(const std::string &bytes, Source source, const std::string &catalog, EntryList &out) {
    Reader r{bytes};
    r(out.message);
    std::vector<HeaderList> headers(r.Count(4));
    for(auto &h : headers) {
        std::vector<std::string> lines;
        r(lines);
        h = std::make_shared<const std::vector<std::string>>(std::move(lines));
    }
    for(auto *all : {&out.folders, &out.files}) {
        const std::uint32_t n = r.Count(64);
        all->reserve(n);
        for(std::uint32_t i = 0; i < n && r.ok; ++i) {
            auto e = std::make_shared<Entry>();
            std::uint32_t with = 0;
            r(with);
            if(with > headers.size()) return false;
            if(with) e->headers = headers[with - 1];
            Fields(*e, r);
            e->source  = source;
            e->catalog = catalog;
            all->push_back(std::move(e));
        }
    }
    return r.ok && r.left.empty();
}

}
