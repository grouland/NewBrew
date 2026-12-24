#include <app/Config.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

#include <catalog/IndexParser.hpp>

namespace pinx::app {
namespace {

using json = nlohmann::json;

// The open index of PortNX's author; "index.tfl", beside it, is encrypted.
constexpr char kDefaultServer[] = "https://portnx.costelabr.com.br/index.json";

// Store presets enter the list once, turned off. Removed entries stay removed.
// Keep this order: new presets go at the end.
struct DefaultStore { bool ports; const char *name, *url; bool retired = false; };
constexpr char kSakuraHome[] = "https://sakurashop.st/";
constexpr char kSakuraIndex[] = "https://sakurashop.st/shop.json";
constexpr DefaultStore kStores[] = {
    {false, "Homebrew App Store", "https://switch.cdn.fortheusers.org/repo.json"},
    //{false, "Ghost eShop PUBLIC", "https://nx.ghostland.at/", true},
    //{false, "Ghost eShop RETRO", "https://nx-retro.ghostland.at/", true},
    {false, "Sakura Shop", kSakuraIndex},
    //{false, "Ultra NX", "https://tinfoil.ultranx.ru/tinfoil", true},
};

// Up to 1.3.1 the data was in the folder of PortNX. Runs until there is a config.json
// in the new one; what is already there is not touched.
void MoveOldData() {
    namespace fs = std::filesystem;
    const fs::path from = "sdmc:/switch/PortNX", to = Config::Dir();
    std::error_code ec;
    if(Config::Exists() || !fs::is_directory(from, ec)) return;
    fs::create_directories(to, ec);
    for(const char *name : {"downloads", "icons"}) {
        if(!fs::is_directory(from / name, ec)) continue;
        if(!fs::exists(to / name, ec)) {
            fs::rename(from / name, to / name, ec);
            if(!ec) continue;
        }
        std::vector<fs::path> files;
        for(fs::directory_iterator it(from / name, ec), end; !ec && it != end; it.increment(ec)) files.push_back(it->path());
        for(const auto &f : files) if(!fs::exists(to / name / f.filename(), ec)) fs::rename(f, to / name / f.filename(), ec);
        fs::remove(from / name, ec);  // only when empty
    }
    // Last, because it is what says that the move is over. PortNX itself may still be
    // in use: a file that only it wrote is copied, not taken away.
    const fs::path old = from / "config.json";
    if(!fs::exists(old, ec)) return;
    std::string text;
    {
        std::ifstream in(old);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if(text.find("\"games_sources\"") != std::string::npos) {
        fs::rename(old, Config::Path(), ec);
        if(!ec) return;
    }
    std::ofstream(Config::Path(), std::ios::trunc) << text;
}

void AddSource(std::vector<CatalogSource> &list, CatalogSource s) {
    TakeLogin(s);
    if(s.url.empty()) return;
    for(const auto &o : list) if(o.url == s.url) return;
    list.push_back(std::move(s));
}

std::string TextField(const json &j, const char *key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string();
}

// False when the key is not there: a file from before the lists existed.
bool ReadSources(const json &j, const char *key, std::vector<CatalogSource> &list) {
    if(!j.contains(key) || !j[key].is_array()) return false;
    for(const auto &s : j[key])
        AddSource(list, {TextField(s, "name"), TextField(s, "url"), TextField(s, "username"), TextField(s, "password"),
                         !(s.is_object() && s.contains("enabled") && s["enabled"].is_boolean()) || s["enabled"].get<bool>()});
    return true;
}

std::string StoreKey(const std::string &url) {
    auto address = SplitAddress(url);
    for(char &c : address.host) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return JoinAddress(address);
}

auto FindStore(std::vector<CatalogSource> &list, const std::string &url) {
    return std::find_if(list.begin(), list.end(), [&](const CatalogSource &s) { return StoreKey(s.url) == url; });
}

void RemoveRetiredStores(Config &c) {
    for(auto *list : {&c.games, &c.ports}) std::erase_if(*list, [](const CatalogSource &source) {
        const auto key = StoreKey(source.url);
        for(const auto &store : kStores) if(store.retired && key == store.url) return true;
        return key == "https://cyrilz87.net/" || key == "https://gandalfsax.com/";
    });
}

void UpdateSakuraAddress(Config &c) {
    auto old = FindStore(c.games, kSakuraHome);
    if(old != c.games.end() && FindStore(c.games, kSakuraIndex) == c.games.end()) old->url = kSakuraIndex;
}

bool AddDefaultStores(Config &c) {
    constexpr int kCount = static_cast<int>(std::size(kStores));
    if(c.default_stores >= kCount) return false;
    for(int i = std::max(0, c.default_stores); i < kCount; ++i) {
        const auto &store = kStores[i];
        if(store.retired) continue;
        auto &list = store.ports ? c.ports : c.games;
        if(FindStore(list, store.url) == list.end()) list.push_back({store.name, store.url, {}, {}, false});
    }
    c.default_stores = kCount;
    return true;
}

json ToJson(const std::vector<CatalogSource> &list) {
    json out = json::array();
    for(const auto &s : list) {
        json o = {{"name", s.name}, {"url", s.url}};
        if(!s.username.empty()) o["username"] = s.username;
        if(!s.password.empty()) o["password"] = s.password;
        if(!s.enabled) o["enabled"] = false;
        out.push_back(std::move(o));
    }
    return out;
}

std::string FirstUrl(const std::vector<CatalogSource> &list) {
    for(const auto &s : list) if(s.enabled) return s.url;
    return "";
}

}

StoreAddress SplitAddress(const std::string &url) {
    StoreAddress a;
    std::size_t from = 0;
    if(const auto scheme = url.find("://"); scheme != std::string::npos) {
        a.protocol = url.substr(0, scheme);
        for(char &c : a.protocol) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        from = scheme + 3;
    }
    const std::size_t end = std::min(url.find_first_of("/?#", from), url.size());
    a.host = url.substr(from, end - from);
    // The colons inside "[::1]" are not the one of the port.
    const auto colon = a.host.rfind(':');
    if(colon != std::string::npos && a.host.find(']', colon) == std::string::npos) {
        a.port = a.host.substr(colon + 1);
        a.host.erase(colon);
    }
    a.path = url.substr(end);
    if(a.path.empty() || a.path.front() != '/') a.path.insert(0, "/");
    return a;
}

std::string JoinAddress(const StoreAddress &a) {
    if(a.host.empty()) return "";
    const bool usual = a.port.empty() || a.port == (a.protocol == "http" ? "80" : "443");
    return a.protocol + "://" + a.host + (usual ? "" : ":" + a.port) + (a.path.rfind('/', 0) == 0 ? "" : "/") + a.path;
}

void TakeLogin(CatalogSource &s) {
    const auto scheme = s.url.find("://");
    if(scheme == std::string::npos) return;
    const std::size_t from = scheme + 3, end = std::min(s.url.find_first_of("/?#", from), s.url.size());
    const auto at = s.url.rfind('@', end);
    if(at == std::string::npos || at < from || at >= end) return;
    const std::string login = s.url.substr(from, at - from);
    const auto colon = login.find(':');
    s.username = catalog::Unescape(login.substr(0, colon));
    s.password = colon == std::string::npos ? std::string() : catalog::Unescape(login.substr(colon + 1));
    s.url.erase(from, at + 1 - from);
}

std::string Config::Dir()  { return "sdmc:/switch/NewBrew"; }
std::string Config::Path() { return Dir() + "/config.json"; }

bool Config::Exists() {
    std::error_code ec;
    return std::filesystem::exists(Path(), ec);
}

Config Config::Load() {
    MoveOldData();
    Config c;
    std::ifstream in(Path());
    if(!in.is_open()) { AddDefaultStores(c); return c; }
    bool read = false;
    bool migrate_sakura = false;
    bool remove_retired = false;
    try {
        json j;
        in >> j;
        if(!ReadSources(j, "games_sources", c.games)) AddSource(c.games, {"", TextField(j, "games_url")});

        if(ReadSources(j, "ports_sources", c.ports)) {
            if(j.contains("default_ports") && j["default_ports"].is_boolean())
                c.default_ports = j["default_ports"].get<bool>();
        } else {
            // One address per tab: an own one took the place of the default server.
            std::string url = TextField(j, "server_url");
            if(url.empty() && j.contains("servers") && j["servers"].is_array() && !j["servers"].empty())
                url = TextField(j["servers"][0], "url");
            c.default_ports = url.empty();
            AddSource(c.ports, {"", url});
        }

        if(j.contains("install_to_nand") && j["install_to_nand"].is_boolean())
            c.install_to_nand = j["install_to_nand"].get<bool>();
        if(j.contains("delete_after_install") && j["delete_after_install"].is_boolean())
            c.delete_after_install = j["delete_after_install"].get<bool>();
        c.discover = TextField(j, "discover");
        if(j.contains("language") && j["language"].is_string())
            c.language = j["language"].get<std::string>();
        if(j.contains("default_stores") && j["default_stores"].is_number_integer())
            c.default_stores = j["default_stores"].get<int>();
        migrate_sakura = j.is_object() && (!j.contains("sakura_index_migrated") || j["sakura_index_migrated"] != true);
        remove_retired = j.is_object() && (!j.contains("retired_stores_removed") || j["retired_stores_removed"] != true);
        read = true;
    }
    catch(...) {}
    if(c.language.empty()) c.language = "pt-BR";
    in.close();
    // A file that could not be read stays as it is.
    if(migrate_sakura) UpdateSakuraAddress(c);
    if(remove_retired) RemoveRetiredStores(c);
    if((AddDefaultStores(c) || migrate_sakura || remove_retired) && read) c.Save();
    return c;
}

std::string Config::DefaultPortsUrl() { return kDefaultServer; }

bool Config::Save() const {
    std::error_code ec;
    std::filesystem::create_directories(Dir(), ec);

    json j;
    // The single addresses are still written for versions that only know them.
    j["server_url"]      = default_ports ? std::string() : FirstUrl(ports);
    j["games_url"]       = FirstUrl(games);
    j["games_sources"]   = ToJson(games);
    j["ports_sources"]   = ToJson(ports);
    j["default_ports"]   = default_ports;
    j["install_to_nand"] = install_to_nand;
    j["delete_after_install"] = delete_after_install;
    j["language"]        = language;
    j["default_stores"]  = default_stores;
    j["sakura_index_migrated"] = true;
    j["retired_stores_removed"] = true;
    if(!discover.empty()) j["discover"] = discover;

    std::ofstream out(Path(), std::ios::trunc);
    if(!out.is_open()) return false;
    out << j.dump(2, ' ', false, json::error_handler_t::replace);
    return out.good();
}

}
