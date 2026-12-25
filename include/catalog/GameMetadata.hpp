#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pinx::catalog {

struct GameMetadata {
    std::string name, genre, description, publisher, icon, banner;
    std::vector<std::string> screenshots;
};

// The language of the app, for all of it: the table of only one is kept.
void SetMetadataLanguage(bool portuguese);

// A local match for the exact ID. The first call after a change of language reads the
// bundled data and, in Portuguese, the optional catalog on the SD card. Call from a worker.
std::shared_ptr<const GameMetadata> OfflineGameMetadata(std::uint64_t id);

}
