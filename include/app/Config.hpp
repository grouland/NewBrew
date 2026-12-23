#pragma once

#include <string>
#include <vector>

namespace pinx::app {

struct CatalogSource {
    std::string name;  // "" = shown by the host of the address
    std::string url;
    std::string username = {}, password = {};  // of a store that asks for them; saved as plain text
};

// Moves "user:password@" from the address to its own fields.
void TakeLogin(CatalogSource &s);

// Persisted app configuration in sdmc:/switch/PortNX/config.json.
struct Config {
    std::vector<CatalogSource> games;   // "Games" catalogs
    std::vector<CatalogSource> ports;   // "Ports" catalogs, besides the default server
    bool default_ports = true;          // the default server is one of the "Ports" catalogs
    std::string language;           // "" = system, "en-US", "pt-BR"

    // Install options
    bool install_to_nand  = false;  // false = SD card (default)
    bool delete_after_install = true;  // the downloaded file, once installed

    static Config Load();
    static std::string DefaultPortsUrl();
    bool Save() const;

    static std::string Dir();
    static std::string Path();
};

}
