#pragma once

#include <string>
#include <vector>

namespace pinx::app {

struct CatalogSource {
    std::string name;  // "" = shown by the host of the address
    std::string url;
    std::string username = {}, password = {};  // of a store that asks for them; saved as plain text
    bool enabled = true;  // false: stays in the list, without being loaded
};

// The parts of an address, as the form of a store asks for them.
struct StoreAddress {
    std::string protocol = "https", host, port, path = "/";  // |port| "" = the usual one
};
StoreAddress SplitAddress(const std::string &url);
std::string  JoinAddress(const StoreAddress &a);  // "" without a host

// Moves "user:password@" from the address to its own fields.
void TakeLogin(CatalogSource &s);

// Persisted app configuration in sdmc:/switch/NewBrew/config.json.
struct Config {
    std::vector<CatalogSource> games;   // "Games" catalogs
    std::vector<CatalogSource> ports;   // "Ports" catalogs, besides the default server
    bool default_ports = false;         // the default server, off until the user turns it on
    std::string language;           // "" = system, "en-US", "pt-BR"

    // Install options
    bool install_to_nand  = false;  // false = SD card (default)
    bool delete_after_install = true;  // the downloaded file, once installed

    int default_stores = 0;  // how many of the stores that come with the app were already added

    bool notice_seen = false;  // the notice about third-party stores, shown once

    std::string discover;  // what Discover shows: "" = everything, "games", "ports"

    static Config Load();
    static bool   Exists();  // false before the first Save()
    static std::string DefaultPortsUrl();
    bool Save() const;

    static std::string Dir();
    static std::string Path();
};

}
