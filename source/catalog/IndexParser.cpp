#include <catalog/IndexParser.hpp>

#include <cctype>
#include <cstdio>
#include <string_view>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace pinx::catalog {
namespace {

using json = nlohmann::json;

std::string ToLower(std::string s) {
    for(char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string ToUpper(std::string s) {
    for(char &c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string StripFragment(const std::string &url) {
    const auto hash = url.find('#');
    return (hash == std::string::npos) ? url : url.substr(0, hash);
}

std::string BaseName(const std::string &url) {
    std::string u = url;
    const auto cut = u.find_first_of("?#");
    if(cut != std::string::npos) {
        u = u.substr(0, cut);
    }
    const auto slash = u.find_last_of('/');
    const std::string name = (slash == std::string::npos) ? u : u.substr(slash + 1);
    return name.empty() ? u : name;
}

std::string ExtensionOf(const std::string &name) {
    const auto dot = name.find_last_of('.');
    if(dot == std::string::npos) {
        return "";
    }
    return ToLower(name.substr(dot + 1));
}

// "scheme:" at the start, before any slash.
bool HasScheme(const std::string &url) {
    const auto colon = url.find(':');
    return colon != std::string::npos && colon > 0 && url.find_first_of("/?#[ ") > colon;
}

bool IsHttp(const std::string &url) {
    const std::string start = ToLower(url.substr(0, 8));
    return start.rfind("http://", 0) == 0 || start.rfind("https://", 0) == 0;
}

// Stores write names as they are; curl refuses an address with a space.
std::string EscapeUrl(const std::string &url) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(url.size());
    for(const char ch : url) {
        const auto c = static_cast<unsigned char>(ch);
        if(c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>') {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        } else out += ch;
    }
    return out;
}

// Absolute address of |url|, or "" when it is not one this app can open.
std::string Resolve(const std::string &url, const std::string &base) {
    if(url.empty()) return "";
    if(IsHttp(url)) return EscapeUrl(DirectUrl(url));
    if(HasScheme(url) || !IsHttp(base)) return "";

    std::string dir = base.substr(0, base.find_first_of("?#"));
    const auto host = dir.find("://") + 3;
    if(url.rfind("//", 0) == 0) return EscapeUrl(dir.substr(0, host - 2) + url);
    const auto root = dir.find('/', host);
    if(url.front() == '/') return EscapeUrl(dir.substr(0, root) + url);
    if(root == std::string::npos) return EscapeUrl(dir + "/" + url);
    // The last part is a file ("index.tfl") or a folder written without the slash.
    const auto slash = dir.rfind('/');
    if(dir.find('.', slash) != std::string::npos) dir.erase(slash + 1);
    else if(dir.back() != '/') dir += '/';
    return EscapeUrl(dir + url);
}

std::string HostOf(const std::string &url) {
    const auto scheme = url.find("://");
    std::string host = scheme == std::string::npos ? url : url.substr(scheme + 3);
    host = host.substr(0, host.find_first_of("/?#"));
    if(const auto at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
    return ToLower(host.substr(0, host.find(':')));
}

// The name comes from the server and becomes a file on the card.
std::string SafeName(const std::string &name) {
    std::string out = name.substr(name.find_last_of("/\\") + 1);  // npos + 1 == 0
    for(char &c : out)
        if(static_cast<unsigned char>(c) < 0x20 || std::string_view(":*?\"<>|").find(c) != std::string_view::npos) c = '_';
    return out == "." || out == ".." ? std::string() : out;
}

// "...#Name [ID][v0].nsp" names the file; without it, the address does.
std::string FileName(const std::string &url) {
    const auto hash = url.find('#');
    if(hash != std::string::npos) {
        const std::string name = SafeName(url.substr(hash + 1));
        if(name.find('.') != std::string::npos) return name;
    }
    return SafeName(BaseName(url));
}

// The "[v65536]" of a file name.
std::string FindVersion(const std::string &name) {
    for(std::size_t i = name.find('['); i != std::string::npos; i = name.find('[', i + 1)) {
        std::size_t end = i + 2;
        if(end > name.size() || (name[i + 1] != 'v' && name[i + 1] != 'V')) continue;
        while(end < name.size() && std::isdigit(static_cast<unsigned char>(name[end]))) ++end;
        if(end > i + 2 && end < name.size() && name[end] == ']') return name.substr(i + 2, end - i - 2);
    }
    return "";
}

std::string HexId(std::uint64_t id) {
    char out[17];
    std::snprintf(out, sizeof(out), "%016llX", static_cast<unsigned long long>(id));
    return out;
}

struct TitleMeta {
    std::string   name;
    std::uint64_t size = 0;
    std::string   version;
    std::string   icon_url;
    std::string   description;
    std::string   notes;
    std::string   publisher;
    std::string   region;
    std::string   genre;
    std::string   ported_from;
    std::uint64_t release_date = 0;
};

std::uint64_t AsUint(const json &j) {
    if(j.is_number_unsigned()) {
        return j.get<std::uint64_t>();
    }
    if(j.is_number_integer()) {
        const long long v = j.get<long long>();
        return v > 0 ? static_cast<std::uint64_t>(v) : 0;
    }
    return 0;
}

std::string StringField(const json &v, const char *key) {
    return (v.contains(key) && v[key].is_string()) ? v[key].get<std::string>() : std::string();
}

std::uint64_t DateField(const json &v, const char *key) {
    if(!v.contains(key)) return 0;
    if(v[key].is_string()) {
        std::string digits;
        for(char c : v[key].get<std::string>()) {
            if(std::isdigit(static_cast<unsigned char>(c))) digits += c;
        }
        if(digits.size() != 8) return 0;
        try { return std::stoull(digits); } catch(...) { return 0; }
    }
    return AsUint(v[key]);
}

// Accepts either a plain "genre" string or a "category" array, the shape most
// titledb exports use.
std::string GenreField(const json &v) {
    std::string genre = StringField(v, "genre");
    if(!genre.empty() || !v.contains("category") || !v["category"].is_array()) return genre;
    for(const auto &c : v["category"]) {
        if(!c.is_string()) continue;
        if(!genre.empty()) genre += ", ";
        genre += c.get<std::string>();
    }
    return genre;
}

std::unordered_map<std::string, TitleMeta> ParseTitledb(const json &j) {
    std::unordered_map<std::string, TitleMeta> db;
    if(!j.contains("titledb") || !j["titledb"].is_object()) {
        return db;
    }
    for(auto it = j["titledb"].begin(); it != j["titledb"].end(); ++it) {
        const json &v = it.value();
        if(!v.is_object()) {
            continue;
        }
        TitleMeta m;
        if(v.contains("name") && v["name"].is_string()) {
            m.name = v["name"].get<std::string>();
        }
        if(v.contains("size")) {
            m.size = AsUint(v["size"]);
        }
        if(v.contains("version")) {
            if(v["version"].is_string()) {
                m.version = v["version"].get<std::string>();
            }
            else if(v["version"].is_number_integer()) {
                const long long ver = v["version"].get<long long>();
                if(ver > 0) {
                    m.version = std::to_string(ver);
                }
            }
        }
        if(v.contains("iconUrl") && v["iconUrl"].is_string()) {
            m.icon_url = v["iconUrl"].get<std::string>();
        }
        m.description  = StringField(v, "description");
        m.notes        = StringField(v, "notes");
        m.publisher    = StringField(v, "publisher");
        m.region       = StringField(v, "region");
        m.ported_from  = StringField(v, "portedFrom");
        m.genre        = GenreField(v);
        m.release_date = DateField(v, "releaseDate");
        db.emplace(ToUpper(it.key()), std::move(m));
    }
    return db;
}

}

std::string DirectUrl(const std::string &url) {
    const auto scheme = url.find("://");
    if(scheme == std::string::npos) return url;
    const std::string clean = url.substr(0, url.find_first_of("?#"));
    const auto root = clean.find('/', scheme + 3);
    if(root == std::string::npos) return url;
    const std::string host = ToLower(clean.substr(scheme + 3, root - scheme - 3));
    // Where each part of "/owner/repository/blob/branch/file" starts.
    const auto second = clean.find('/', root + 1);
    if(second == std::string::npos) return url;
    const auto third = clean.find('/', second + 1);
    if((host == "github.com" || host == "www.github.com") && third != std::string::npos && clean.compare(third, 6, "/blob/") == 0)
        return clean.substr(0, third) + "/raw/" + clean.substr(third + 6);
    if(host == "gist.github.com" && third == std::string::npos && second + 1 < clean.size()) return clean + "/raw";
    return url;
}

std::string Unescape(const std::string &raw) {
    std::string s;
    for(std::size_t i = 0; i < raw.size(); ++i) {
        if(raw[i] == '%' && i + 2 < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
           std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            s += static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else s += raw[i];
    }
    return s;
}

std::uint64_t FindTitleId(const std::string &s) {
    std::size_t run = 0;
    for(std::size_t i = 0; i <= s.size(); ++i) {
        if(i < s.size() && std::isxdigit(static_cast<unsigned char>(s[i]))) { ++run; continue; }
        if(run == 16 && s[i - 16] == '0') return std::stoull(s.substr(i - 16, 16), nullptr, 16);
        run = 0;
    }
    return 0;
}

ParseResult ParseIndex(const std::string &body, const std::string &base_url) {
    ParseResult r;

    json j;
    try {
        j = json::parse(body);
    }
    catch(const std::exception &e) {
        r.error = std::string("invalid JSON: ") + e.what();
        return r;
    }

    if(!j.is_object()) {
        r.error = "index is not a JSON object";
        return r;
    }

    if(j.contains("error") && j["error"].is_string()) {
        const std::string err = j["error"].get<std::string>();
        if(!err.empty()) {
            r.error = err;
            return r;
        }
    }
    if(j.contains("success") && j["success"].is_string()) {
        r.message = j["success"].get<std::string>();
    }

    // The store says where it may be opened from; a copy elsewhere is not it.
    if(const std::string from = StringField(j, "referrer"); !from.empty() && HostOf(from) != HostOf(base_url)) {
        r.error = "this store can only be opened from " + HostOf(from);
        return r;
    }

    std::shared_ptr<const std::vector<std::string>> headers;
    if(j.contains("headers") && j["headers"].is_array()) {
        std::vector<std::string> list;
        for(const auto &h : j["headers"]) {
            if(!h.is_string()) continue;
            std::string line = h.get<std::string>();
            if(line.find(':') != std::string::npos && line.find_first_of("\r\n") == std::string::npos) list.push_back(std::move(line));
        }
        if(!list.empty()) headers = std::make_shared<const std::vector<std::string>>(std::move(list));
    }

    const std::unordered_map<std::string, TitleMeta> titledb = ParseTitledb(j);
    std::size_t skipped = 0;

    auto add_folder = [&](const std::string &raw, const std::string &title, bool same_store) {
        CatalogItem it;
        it.kind = EntryKind::Directory;
        it.url  = Resolve(StripFragment(raw), base_url);
        if(it.url.empty()) { ++skipped; return; }
        std::string path = it.url;
        while(!path.empty() && path.back() == '/') path.pop_back();
        it.name    = title.empty() ? BaseName(path) : title;
        if(same_store) it.headers = headers;
        r.items.push_back(std::move(it));
    };

    if(j.contains("directories") && j["directories"].is_array()) {
        for(const auto &d : j["directories"]) {
            if(!d.is_string()) {
                continue;
            }
            add_folder(d.get<std::string>(), "", true);
        }
    }

    // Other stores this one points to: shown as folders, never added by themselves.
    if(j.contains("locations") && j["locations"].is_array()) {
        for(const auto &l : j["locations"]) {
            if(l.is_string()) add_folder(l.get<std::string>(), "", false);
            else if(l.is_object() && StringField(l, "action") != "disable" && !StringField(l, "url").empty())
                add_folder(StringField(l, "url"), StringField(l, "title"), false);
        }
    }

    if(j.contains("files") && j["files"].is_array()) {
        for(const auto &f : j["files"]) {
            CatalogItem it;
            it.kind = EntryKind::File;

            std::string raw_url;
            if(f.is_string()) {
                raw_url = f.get<std::string>();
            }
            else if(f.is_object()) {
                if(f.contains("url") && f["url"].is_string()) {
                    raw_url = f["url"].get<std::string>();
                }
                if(f.contains("size")) {
                    it.size = AsUint(f["size"]);
                    it.size_authoritative = it.size > 0;
                }
                if(f.contains("name") && f["name"].is_string()) {
                    it.name = f["name"].get<std::string>();
                }
                if(f.contains("version") && f["version"].is_string()) {
                    it.version = f["version"].get<std::string>();
                }
                for(const char *hk : {"sha256", "hash"}) {
                    if(f.contains(hk) && f[hk].is_string()) {
                        it.sha256 = ToLower(f[hk].get<std::string>());
                        break;
                    }
                }
            }
            else {
                continue;
            }

            if(raw_url.empty()) {
                continue;
            }

            const std::string clean = StripFragment(raw_url);
            it.url      = Resolve(clean, base_url);
            if(it.url.empty()) { ++skipped; continue; }
            it.filename = FileName(raw_url);
            it.format   = ExtensionOf(it.filename);
            it.headers  = headers;

            const std::string plain = Unescape(it.filename);
            it.title_id = FindTitleId(plain);
            if(it.title_id == 0) it.title_id = FindTitleId(Unescape(BaseName(clean)));
            if(it.version.empty()) it.version = FindVersion(plain);
            if(it.title_id != 0) {
                const auto found = titledb.find(HexId(it.title_id));
                if(found != titledb.end()) {
                    const TitleMeta &m = found->second;
                    if(it.name.empty())    it.name     = m.name;
                    if(it.size == 0)       it.size     = m.size;
                    if(it.version.empty()) it.version  = m.version;
                    it.icon_url     = Resolve(m.icon_url, base_url);
                    it.description  = m.description;
                    it.notes        = m.notes;
                    it.publisher    = m.publisher;
                    it.region       = m.region;
                    it.genre        = m.genre;
                    it.ported_from  = m.ported_from;
                    it.release_date = m.release_date;
                }
            }
            for(const char *k : {"tid", "title_id", "titleId"}) {
                if(f.is_object() && f.contains(k)) {
                    const auto &tv = f[k];
                    if(tv.is_string()) {
                        try { it.title_id = std::stoull(tv.get<std::string>(), nullptr, 16); } catch(...) {}
                    } else if(tv.is_number_unsigned()) {
                        it.title_id = tv.get<std::uint64_t>();
                    }
                    break;
                }
            }

            if(it.name.empty()) {
                it.name = it.filename;
            }
            r.items.push_back(std::move(it));
        }
    }

    if(r.items.empty() && skipped > 0) {
        r.error = "the store only has addresses this app does not open (gdrive:, 1f:...)";
        return r;
    }

    r.ok = true;
    return r;
}

}
