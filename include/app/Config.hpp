#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace pinx::app {

struct CatalogSource {
    std::string name;  // "" = shown by the host of the address
    std::string url;
    std::string username = {}, password = {};  // of a store that asks for them; saved as plain text
    bool enabled = true;  // false: stays in the list, without being loaded
    bool operator==(const CatalogSource &) const = default;
};

// The parts of an address, as the form of a store asks for them.
struct StoreAddress {
    std::string protocol = "https", host, port, path = "/";  // |port| "" = the usual one
};
StoreAddress SplitAddress(const std::string &url);
std::string  JoinAddress(const StoreAddress &a);  // "" without a host

// Moves "user:password@" from the address to its own fields.
void TakeLogin(CatalogSource &s);

// The rules of the form of a store, on the console and in the page of the web connection.
// Each returns the text of what is wrong ("settings.bad_port"), or nullptr.
bool ValidPort(const std::string &s);
// A host, or a whole address in its place: it fills the other parts, and |login| when it brings one.
const char *TypeAddress(StoreAddress &a, CatalogSource &login, const std::string &text);
// Whether |a| may be in |list|. |except|: the place of the one being changed, or -1.
const char *StoreProblem(const StoreAddress &a, const std::vector<CatalogSource> &list, std::ptrdiff_t except = -1);

// Free programs made by the community: https://hb-app.store/switch
inline constexpr const char *kHomebrewStore = "https://switch.cdn.fortheusers.org/repo.json";

// Persisted app configuration in sdmc:/switch/NewBrew/config.json.
struct Config {
    std::vector<CatalogSource> games;   // "Games" catalogs
    std::vector<CatalogSource> ports;   // "Ports" catalogs
    // "Homebrew" catalogs, including the default for configurations without this list.
    std::vector<CatalogSource> homebrew = {{"Homebrew App Store", kHomebrewStore}};
    std::string language;           // "" = system, "en-US", "pt-BR", "es"

    // Install options
    bool install_to_nand  = false;  // false = SD card (default)
    bool several_connections = false;  // large files come on more than one, when that is faster
    bool delete_after_install = true;  // the downloaded file, once installed

    bool auto_update = false;  // a new version is downloaded and takes the place of this one
    bool beta_updates = false; // pre-releases count as new versions too

    // The app in a browser of the local network. The key is what a browser keeps once the PIN
    // was typed: a new PIN brings a new key, and all of them are out.
    bool web = false;
    std::string web_pin, web_key;

    bool side_menu = false;    // the tabs on the left, instead of on the top

    // Updates the user does not want to hear about: what is installed, and up to which version.
    std::map<std::string, std::string> ignored_updates;

    std::string discover;  // what Discover shows: "" = everything, "games", "ports", "homebrew"
    std::string discover_order;  // of its rows, as in SortKey(); "" = the best rated first

    static Config Load();
    static bool   Exists();  // false before the first Save()
    bool Save() const;

    static std::string Dir();
    static std::string Path();
};

}
