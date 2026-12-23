#include <app/Config.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include <catalog/IndexParser.hpp>

namespace pinx::app {
namespace {

using json = nlohmann::json;

// The open index of PortNX's author; "index.tfl", beside it, is encrypted.
constexpr char kDefaultServer[] = "https://portnx.costelabr.com.br/index.json";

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
        AddSource(list, {TextField(s, "name"), TextField(s, "url"), TextField(s, "username"), TextField(s, "password")});
    return true;
}

json ToJson(const std::vector<CatalogSource> &list) {
    json out = json::array();
    for(const auto &s : list) {
        json o = {{"name", s.name}, {"url", s.url}};
        if(!s.username.empty()) o["username"] = s.username;
        if(!s.password.empty()) o["password"] = s.password;
        out.push_back(std::move(o));
    }
    return out;
}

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

std::string Config::Dir()  { return "sdmc:/switch/PortNX"; }
std::string Config::Path() { return Dir() + "/config.json"; }

Config Config::Load() {
    Config c;
    std::ifstream in(Path());
    if(!in.is_open()) return c;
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
        if(j.contains("language") && j["language"].is_string())
            c.language = j["language"].get<std::string>();
    }
    catch(...) {}
    if(c.language.empty()) c.language = "pt-BR";
    return c;
}

std::string Config::DefaultPortsUrl() { return kDefaultServer; }

bool Config::Save() const {
    std::error_code ec;
    std::filesystem::create_directories(Dir(), ec);

    json j;
    // The single addresses are still written for versions that only know them.
    j["server_url"]      = default_ports || ports.empty() ? std::string() : ports.front().url;
    j["games_url"]       = games.empty() ? std::string() : games.front().url;
    j["games_sources"]   = ToJson(games);
    j["ports_sources"]   = ToJson(ports);
    j["default_ports"]   = default_ports;
    j["install_to_nand"] = install_to_nand;
    j["delete_after_install"] = delete_after_install;
    j["language"]        = language;

    std::ofstream out(Path(), std::ios::trunc);
    if(!out.is_open()) return false;
    out << j.dump(2, ' ', false, json::error_handler_t::replace);
    return out.good();
}

}
