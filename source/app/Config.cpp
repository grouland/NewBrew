#include <app/Config.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

#include <app/Files.hpp>
#include <catalog/IndexParser.hpp>

namespace pinx::app {
namespace {

using json = nlohmann::json;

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

// A file from before the Homebrew tab. The store of that tab may have been added by hand
// to another one, as the README used to say: it moves, or everything would show twice.
void MoveHomebrewStore(Config &c) {
    const auto is_it = [](const CatalogSource &s) { return s.url == kHomebrewStore; };
    for(auto *list : {&c.games, &c.ports}) {
        const auto it = std::find_if(list->begin(), list->end(), is_it);
        if(it != list->end()) c.homebrew = {*it};
        std::erase_if(*list, is_it);
    }
}

// Not an object when the file is missing or cannot be read.
json ReadObject(const std::string &path) {
    std::ifstream in(path);
    return in.is_open() ? json::parse(in, nullptr, false) : json();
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

bool ValidPort(const std::string &s) {
    if(s.empty() || s.size() > 5 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    const int n = std::stoi(s);
    return n > 0 && n < 65536;
}

const char *TypeAddress(StoreAddress &a, CatalogSource &login, const std::string &text) {
    const bool whole = text.find("://") != std::string::npos;
    CatalogSource typed{"", whole ? text : a.protocol + "://" + text};
    TakeLogin(typed);  // "user:password@host" fills the other fields
    const auto to = SplitAddress(typed.url);
    if(to.protocol != "http" && to.protocol != "https") return "settings.bad_protocol";
    if(!to.port.empty() && !ValidPort(to.port)) return "settings.bad_port";
    a.protocol = to.protocol;
    a.host     = to.host;
    if(whole || !to.port.empty()) a.port = to.port;
    if(whole || to.path != "/")   a.path = to.path;
    if(!typed.username.empty() || !typed.password.empty()) {
        login.username = typed.username;
        login.password = typed.password;
    }
    return nullptr;
}

const char *StoreProblem(const StoreAddress &a, const std::vector<CatalogSource> &list, std::ptrdiff_t except) {
    if(a.host.empty()) return "settings.need_host";
    if(a.protocol != "http" && a.protocol != "https") return "settings.bad_protocol";
    if(!a.port.empty() && !ValidPort(a.port)) return "settings.bad_port";
    // The usual port may be written in one and not in the other.
    const auto same = [](const std::string &url) { return JoinAddress(SplitAddress(url)); };
    const std::string url = same(JoinAddress(a));
    for(std::size_t i = 0; i < list.size(); ++i)
        if(static_cast<std::ptrdiff_t>(i) != except && same(list[i].url) == url) return "settings.repeated";
    return nullptr;
}

std::string Config::Dir()  { return "sdmc:/switch/NewBrew"; }
std::string Config::Path() { return Dir() + "/config.json"; }

bool Config::Exists() {
    std::error_code ec;
    return std::filesystem::exists(Path(), ec) || std::filesystem::exists(Path() + ".bak", ec);
}

Config Config::Load() {
    MoveOldData();
    Config c;
    if(!Exists()) {
        c.games = {{"Sakura Shop", "https://sakurashop.st/shop.json"}};
        c.ports = {{"PortNX", "https://portnx.costelabr.com.br/index.json"}};
        return c;
    }
    json j = ReadObject(Path());
    if(!j.is_object()) {
        // Cut short or edited by hand. The one before it has the stores; this one is kept
        // aside, because the next Save() would erase what can still be read in it.
        std::error_code ec;
        std::filesystem::remove(Path() + ".bad", ec);
        std::filesystem::rename(Path(), Path() + ".bad", ec);
        j = ReadObject(Path() + ".bak");
        if(!j.is_object()) j = json::object();
    }
    try {
        if(!ReadSources(j, "games_sources", c.games)) AddSource(c.games, {"", TextField(j, "games_url")});

        if(!ReadSources(j, "ports_sources", c.ports)) {
            std::string url = TextField(j, "server_url");
            if(url.empty() && j.contains("servers") && j["servers"].is_array() && !j["servers"].empty())
                url = TextField(j["servers"][0], "url");
            AddSource(c.ports, {"", url});
        }

        if(std::vector<CatalogSource> list; ReadSources(j, "homebrew_sources", list)) c.homebrew = std::move(list);
        else MoveHomebrewStore(c);

        if(j.contains("install_to_nand") && j["install_to_nand"].is_boolean())
            c.install_to_nand = j["install_to_nand"].get<bool>();
        if(j.contains("delete_after_install") && j["delete_after_install"].is_boolean())
            c.delete_after_install = j["delete_after_install"].get<bool>();
        if(j.contains("auto_update") && j["auto_update"].is_boolean())
            c.auto_update = j["auto_update"].get<bool>();
        if(j.contains("beta_updates") && j["beta_updates"].is_boolean())
            c.beta_updates = j["beta_updates"].get<bool>();
        if(j.contains("several_connections") && j["several_connections"].is_boolean())
            c.several_connections = j["several_connections"].get<bool>();
        if(j.contains("web") && j["web"].is_boolean())
            c.web = j["web"].get<bool>();
        c.web_pin = TextField(j, "web_pin");
        c.web_key = TextField(j, "web_key");
        if(j.contains("side_menu") && j["side_menu"].is_boolean())
            c.side_menu = j["side_menu"].get<bool>();
        if(j.contains("ignored_updates") && j["ignored_updates"].is_object())
            for(const auto &[key, version] : j["ignored_updates"].items()) if(version.is_string()) c.ignored_updates[key] = version.get<std::string>();
        c.discover = TextField(j, "discover");
        c.discover_order = TextField(j, "discover_order");
        if(j.contains("language") && j["language"].is_string())
            c.language = j["language"].get<std::string>();
    }
    catch(...) {}
    if(c.language.empty()) c.language = "pt-BR";
    return c;
}

bool Config::Save() const {
    std::error_code ec;
    std::filesystem::create_directories(Dir(), ec);

    json j;
    // The single addresses are still written for versions that only know them.
    j["server_url"]      = FirstUrl(ports);
    j["games_url"]       = FirstUrl(games);
    j["games_sources"]   = ToJson(games);
    j["ports_sources"]   = ToJson(ports);
    j["homebrew_sources"] = ToJson(homebrew);
    j["install_to_nand"] = install_to_nand;
    j["delete_after_install"] = delete_after_install;
    j["auto_update"]     = auto_update;
    j["beta_updates"]    = beta_updates;
    j["several_connections"] = several_connections;
    j["web"]             = web;
    if(!web_pin.empty()) j["web_pin"] = web_pin;
    if(!web_key.empty()) j["web_key"] = web_key;
    j["side_menu"]       = side_menu;
    j["language"]        = language;
    if(!discover.empty()) j["discover"] = discover;
    if(!discover_order.empty()) j["discover_order"] = discover_order;
    if(!ignored_updates.empty()) j["ignored_updates"] = ignored_updates;

    return WriteWhole(Path(), j.dump(2, ' ', false, json::error_handler_t::replace));
}

}
