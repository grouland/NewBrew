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

enum class Language { English, Portuguese, Spanish };
Language LanguageOf(const std::string &code);  // "pt-BR", "es"; English for any other
const char *ShortCode(Language language);      // "pt"

// The language of the app, for all of it.
void SetMetadataLanguage(Language language);
Language MetadataLanguage();
// The optional catalog the user may put on the SD card, used in Portuguese.
const char *UserMetadataPath();

// A local match for the exact ID; null when nothing is known of it. The first call reads the
// bundled data and, in Portuguese, the optional catalog. Without |images|, which only
// the page of the game shows, the banner and the screenshots are left out: a catalog asks
// for thousands of games. Call from a worker.
std::shared_ptr<const GameMetadata> OfflineGameMetadata(std::uint64_t id, bool images = true);

}
