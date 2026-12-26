#pragma once

#include <string>
#include <vector>

#include <ui/CatalogStore.hpp>

namespace pinx::ui {

// The items of an index ready to be shown, as bytes to keep on the card: opening them
// again skips reading the index and working out names, genres, covers and families.
// Raise it when Entry, or what is worked out for it, changes: what is kept is then left
// aside and made again.
constexpr int kEntryPackFormat = 1;

struct EntryList {
    std::string           message;  // of the store
    std::vector<EntryRef> folders, files;  // before they are joined: without options, DLC or updates
};

// "" when there is something it does not know how to keep.
std::string PackEntries(const EntryList &list);
// The tab and the catalog are not in the bytes: the same store may be in two tabs.
// False: they are not whole, and |out| is of no use.
bool UnpackEntries(const std::string &bytes, Source source, const std::string &catalog, EntryList &out);

}
