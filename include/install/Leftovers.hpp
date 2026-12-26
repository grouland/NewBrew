#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <switch.h>

// What an installation that did not finish left in the console: whole contents, and the
// one that was coming. Written down by the address of the package (only its hash is
// kept), so that trying again goes on from there and what nobody wants any more is
// deleted. No game uses any of it until the installation ends.
namespace pinx::install::leftovers {

// A content written up to |written|, with the hash of that much of it.
struct Held {
    std::uint64_t written = 0, size = 0;
    Sha256Context sha{};
};

void AddContent(NcmStorageId storage, const NcmContentId &id, const std::string &url);
void Hold(NcmStorageId storage, const NcmContentId &id, const std::string &url, const Held &held);
// It is no longer held: from here on it is being written again.
std::optional<Held> Take(NcmStorageId storage, const NcmContentId &id, const std::string &url);

// Room a content that is held already takes in the console. 0 = it is not there.
std::uint64_t Reserved(NcmStorageId storage, const NcmContentId &id, const std::string &url);
// How much of the package need not come again.
std::uint64_t Kept(const std::string &url);

// The package was installed in |storage| with |used|: the rest of its leftovers is deleted.
void Settle(const std::string &url, NcmStorageId storage, const std::vector<NcmContentId> &used);
// Deletes those of every other package. Takes time: not on the thread of the interface.
void KeepOnly(const std::vector<std::string> &urls);

}
