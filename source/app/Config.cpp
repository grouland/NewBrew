#include <app/Config.hpp>

#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

namespace pinx::app {
namespace {

using json = nlohmann::json;

std::string DefaultServerUrl() {
    constexpr unsigned char kKey = 0x5A;
    constexpr unsigned char kEncoded[] = {
        0x32, 0x2E, 0x2E, 0x2A, 0x29, 0x60, 0x75, 0x75,
        0x2A, 0x35, 0x28, 0x2E, 0x34, 0x22, 0x74, 0x39,
        0x35, 0x29, 0x2E, 0x3F, 0x36, 0x3B, 0x38, 0x28,
        0x74, 0x39, 0x35, 0x37, 0x74, 0x38, 0x28, 0x75,
        0x33, 0x34, 0x3E, 0x3F, 0x22, 0x74, 0x2E, 0x3C,
        0x36
    };

    std::string url;
    url.reserve(sizeof(kEncoded));
    for(const unsigned char b : kEncoded) {
        url.push_back(static_cast<char>(b ^ kKey));
    }
    return url;
}

void AddSource(std::vector<CatalogSource> &list, CatalogSource s) {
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
    for(const auto &s : j[key]) AddSource(list, {TextField(s, "name"), TextField(s, "url")});
    return true;
}

json ToJson(const std::vector<CatalogSource> &list) {
    json out = json::array();
    for(const auto &s : list) out.push_back({{"name", s.name}, {"url", s.url}});
    return out;
}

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

std::string Config::DefaultPortsUrl() { return DefaultServerUrl(); }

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
