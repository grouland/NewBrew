#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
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

// A list of genres of the eShop, separated by commas, in the language; what is not known stays.
std::string LocalGenres(std::string_view text, Language language);

// What the critics gave a game, from 1 to 100, as Metacritic sums it up; 0 = not known.
struct CriticScore {
    int              value = 0;
    std::string_view platform;  // of the version reviewed, when it is not the one of the Switch
};
// Of a base game, from the bundled table. The first call reads it: call from a worker.
CriticScore CriticScoreOf(std::uint64_t base_id);
// Of the game that a port brings, by the name the store gives the port. Same rules.
CriticScore PortScoreOf(std::string_view name);

// A local match for the exact ID; null when nothing is known of it. The first call reads the
// bundled data and, in Portuguese, the optional catalog. Without |images|, which only
// the page of the game shows, the banner and the screenshots are left out: a catalog asks
// for thousands of games. Call from a worker.
std::shared_ptr<const GameMetadata> OfflineGameMetadata(std::uint64_t id, bool images = true);

}
