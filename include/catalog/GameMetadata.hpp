#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pinx::catalog {

struct GameMetadata {
    std::string name, genre, description, publisher, icon, banner;
    std::vector<std::string> screenshots;
};

// A local match for the exact ID. The first call for each language reads the
// bundled data and, in Portuguese, the optional catalog on the SD card.
// Call from a worker. The returned record stays valid while the app runs.
const GameMetadata *OfflineGameMetadata(std::uint64_t id, bool portuguese);

}
