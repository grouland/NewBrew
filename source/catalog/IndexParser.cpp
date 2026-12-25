#include <catalog/IndexParser.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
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

// "" when it is not one: comparing with something else would refuse every download.
std::string Sha256Text(std::string s) {
    s = ToLower(std::move(s));
    const bool ok = s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
    return ok ? s : std::string();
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

bool IsVersionTag(std::string_view tag) {
    bool prefix = false;
    if(tag.starts_with('V')) {
        tag.remove_prefix(1);
        prefix = true;
    }
    if(tag.empty() || (!prefix && tag != "0" && tag.size() < 5 && tag.find('.') == std::string_view::npos)) return false;
    bool digit = false;
    for(char c : tag) {
        if(c >= '0' && c <= '9') digit = true;
        else if(c == '.' && digit) digit = false;
        else return false;
    }
    return digit;
}

bool IsPackageTag(std::string tag) {
    tag = ToUpper(std::move(tag));
    if(tag.size() == 16 && FindTitleId(tag) != 0) return true;
    if(IsVersionTag(tag)) return true;
    for(const char *label : {"BASE", "APP", "XCI", "US", "USA", "JP", "JPN", "EU", "EUR", "AS", "ASIA", "KR", "KOR", "BR", "WORLD"})
        if(tag == label) return true;
    return false;
}

bool IsSiteTag(std::string_view tag) {
    const auto dot = tag.rfind('.');
    if(dot == std::string_view::npos || dot == 0 || tag.size() - dot < 3) return false;
    return std::all_of(tag.begin(), tag.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-'; }) &&
           std::all_of(tag.begin() + dot + 1, tag.end(), [](unsigned char c) { return std::isalpha(c) != 0; });
}

std::unordered_map<std::uint64_t, std::string> ReadGameIcons() {
    std::unordered_map<std::uint64_t, std::string> icons;
    std::vector<char> buffer(256 * 1024);  // before |in|, which uses it until the end
    std::ifstream in;
    in.rdbuf()->pubsetbuf(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    in.open("romfs:/title-icons.tsv");
    for(std::string line; std::getline(in, line);) {
        constexpr std::size_t hex_id_length = 16, icon_length = 64;
        if(line.ends_with('\r')) line.pop_back();
        if(line.size() != hex_id_length + 1 + icon_length || line[hex_id_length] != '\t') continue;
        std::uint64_t id = 0;
        const char *end = line.data() + hex_id_length;
        const auto result = std::from_chars(line.data(), end, id, 16);
        if(result.ec != std::errc{} || result.ptr != end) continue;
        const auto hex = [](unsigned char c) { return std::isxdigit(c) != 0; };
        if(std::all_of(line.begin() + hex_id_length + 1, line.end(), hex)) icons.emplace(id, line.substr(hex_id_length + 1));
    }
    return icons;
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
        return std::strtoull(digits.c_str(), nullptr, 10);
    }
    const std::uint64_t day = AsUint(v[key]);
    return day > 99991231 ? 0 : day;  // a digit too many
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

// The Homebrew App Store writes its line breaks as "\\n".
std::string Lines(std::string s) {
    for(std::size_t i = 0; (i = s.find("\\n", i)) != std::string::npos; ++i) s.replace(i, 2, "\n");
    const auto from = s.find_first_not_of(" \t\r\n");
    return from == std::string::npos ? "" : s.substr(from, s.find_last_not_of(" \t\r\n") + 1 - from);
}

// repo.json: each package is "zips/<name>.zip" beside it, with the files where they
// go on the card. The addresses follow from the name.
void ParsePackages(const json &list, const std::string &base_url, const GenreNames &genres, std::vector<CatalogItem> &out) {
    for(const auto &p : list) {
        if(!p.is_object()) continue;
        const std::string id = StringField(p, "name");
        if(id.empty() || id.find_first_of("/\\?#%") != std::string::npos || id.front() == '.') continue;
        CatalogItem it;
        it.url      = Resolve("zips/" + id + ".zip", base_url);
        if(it.url.empty()) return;
        it.icon_url = Resolve("packages/" + id + "/icon.png", base_url);
        it.filename = SafeName(id + ".zip");
        it.format   = "zip";
        it.name     = Lines(StringField(p, "title"));
        if(it.name.empty()) it.name = id;
        it.version  = StringField(p, "version");
        it.sha256   = Sha256Text(StringField(p, "sha256"));
        if(p.contains("filesize")) it.size = AsUint(p["filesize"]) * 1024;  // rounded down
        it.publisher   = StringField(p, "author");
        it.description = Lines(StringField(p, "description"));
        const std::string more = Lines(StringField(p, "details"));
        if(!more.empty() && more != it.description) it.description += (it.description.empty() ? "" : "\n") + more;
        const std::string category = StringField(p, "category");
        const auto name = genres.find(category);
        it.genre = name == genres.end() ? category : name->second;
        // "25/02/2026"
        const std::string day = StringField(p, "appCreated");
        if(day.size() == 10 && day[2] == '/' && day[5] == '/')
            it.release_date = DateField({{"d", day.substr(6) + day.substr(3, 2) + day.substr(0, 2)}}, "d");
        out.push_back(std::move(it));
    }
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

std::string PackageTitle(const std::string &filename, const std::string &format) {
    if(format != "nsp" && format != "nsz" && format != "xci" && format != "xcz") return filename;
    const auto dot = filename.find_last_of('.');
    if(dot == std::string::npos || ToLower(filename.substr(dot + 1)) != format) return filename;
    std::string name = filename.substr(0, dot);
    auto end = name.find_last_not_of(" \t");
    if(end != std::string::npos && name[end] == ')') {
        const auto start = name.rfind('(', end);
        if(start != std::string::npos && IsSiteTag(std::string_view(name).substr(start + 1, end - start - 1)) &&
           FindTitleId(name.substr(0, start)) != 0) {
            name.erase(start);
            end = name.find_last_not_of(" \t");
        }
    }
    while(end != std::string::npos && name[end] == ']') {
        const auto start = name.rfind('[', end);
        if(start == std::string::npos) break;
        if(IsPackageTag(name.substr(start + 1, end - start - 1))) name.erase(start, end - start + 1);
        end = start == 0 ? std::string::npos : name.find_last_not_of(" \t", start - 1);
    }
    const auto first = name.find_first_not_of(" \t");
    return first == std::string::npos ? filename : name.substr(first, name.find_last_not_of(" \t") - first + 1);
}

std::string GameCoverUrl(std::uint64_t title_id) {
    if((title_id >> 56) != 1) return "";
    static const auto icons = ReadGameIcons();  // accessed by catalog workers only
    auto icon = icons.find(title_id);
    if(icon == icons.end()) {
        const auto suffix = title_id & 0xFFF;
        if(suffix == 0x800) icon = icons.find(title_id ^ 0x800);  // update
        else if(suffix > 0 && suffix < 0x800) icon = icons.find((title_id ^ 0x1000) & ~0xFFFULL);  // DLC
    }
    return icon == icons.end() ? "" : std::string(kGameCoverCdn) + icon->second + ".jpg";
}

namespace {

// Reads again an index that did not open, only to say where it is wrong.
struct WhyInvalid : json::json_sax_t {
    std::string text = "unknown error";
    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(json::number_integer_t) override { return true; }
    bool number_unsigned(json::number_unsigned_t) override { return true; }
    bool number_float(json::number_float_t, const std::string &) override { return true; }
    bool string(std::string &) override { return true; }
    bool binary(json::binary_t &) override { return true; }
    bool start_object(std::size_t) override { return true; }
    bool key(std::string &) override { return true; }
    bool end_object() override { return true; }
    bool start_array(std::size_t) override { return true; }
    bool end_array() override { return true; }
    bool parse_error(std::size_t, const std::string &, const nlohmann::detail::exception &e) override {
        text = e.what();  // "[json.exception.parse_error.101] parse error at line 1..."
        if(const auto end = text.find("] "); end != std::string::npos) text.erase(0, end + 2);
        return false;
    }
};

}

ParseResult ParseIndex(const std::string &body, const std::string &base_url, const GenreNames &genres, const std::string &asked) {
    ParseResult r;

    // Without exceptions: Ryujinx ends the app when one is thrown.
    const json j = json::parse(body, nullptr, false, true);  // stores written by hand have comments
    if(j.is_discarded()) {
        WhyInvalid why;
        json::sax_parse(body, &why, json::input_format_t::json, true, true);
        r.error = "invalid JSON: " + why.text;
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
    if(const std::string from = StringField(j, "referrer"); !from.empty() && HostOf(from) != HostOf(base_url) && HostOf(from) != HostOf(asked)) {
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

    if(j.contains("packages") && j["packages"].is_array()) ParsePackages(j["packages"], base_url, genres, r.items);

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
                        it.sha256 = Sha256Text(f[hk].get<std::string>());
                        if(!it.sha256.empty()) break;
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
            if(it.filename.empty()) it.filename = SafeName(it.name);  // ".../?id=5"
            if(it.filename.empty()) { ++skipped; continue; }
            it.format   = ExtensionOf(it.filename);
            it.headers  = headers;

            const std::string plain = Unescape(it.filename);
            it.title_id = FindTitleId(plain);
            if(it.title_id == 0) it.title_id = FindTitleId(Unescape(BaseName(clean)));
            if(it.version.empty()) it.version = FindVersion(plain);
            for(const char *k : {"tid", "title_id", "titleId"}) {
                if(f.is_object() && f.contains(k)) {
                    const auto &tv = f[k];
                    if(tv.is_string()) {
                        const std::string text = tv.get<std::string>();
                        if(const auto id = std::strtoull(text.c_str(), nullptr, 16); id != 0) it.title_id = id;
                    } else if(tv.is_number_unsigned()) {
                        it.title_id = tv.get<std::uint64_t>();
                    }
                    break;
                }
            }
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
            if(it.name.empty()) {
                it.name = it.filename;
                it.name_from_filename = true;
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
