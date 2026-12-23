#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <catalog/CatalogItem.hpp>

namespace pinx::catalog {

struct ParseResult {
    bool        ok = false;
    std::string error;                 // set when !ok
    std::string message;               // optional server "success" text
    std::vector<CatalogItem> items;    // directories first, then files
};

// Parse a JSON index in the common store format (the one of Tinfoil): top-level
// object with optional "files", "directories", "locations", "headers",
// "referrer", "titledb", "success" and "error" keys. "files" entries may be a
// bare URL string or an object {url, size, name, version}; "#name.nsp" at the
// end of an URL is the name of the file. Relative URLs are resolved against
// |base_url|. Addresses that are not HTTP (gdrive:, 1f:...) are left out.
ParseResult ParseIndex(const std::string &body, const std::string &base_url);

// The page GitHub shows for a file ("/blob/", or a gist) turned into the address
// of the file itself; any other address comes back as it is.
std::string DirectUrl(const std::string &url);

// "%20" and the like, as they come in addresses, back to text.
std::string Unescape(const std::string &raw);
// A title ID anywhere in the name, as in "Name [0100000000010000][v0].nsp"; 0 = none.
std::uint64_t FindTitleId(const std::string &name);

}
