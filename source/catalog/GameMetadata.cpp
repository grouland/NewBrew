#include <catalog/GameMetadata.hpp>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <array>
#include <charconv>
#include <fstream>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include <catalog/IndexParser.hpp>

namespace pinx::catalog {
namespace {

using json = nlohmann::json;
using MetadataTable = std::unordered_map<std::uint64_t, GameMetadata>;

constexpr char kSnapshot[] = "romfs:/game-metadata.tsv";
constexpr char kPortugueseCatalog[] = "sdmc:/switch/NewBrew/PT_BR_catalog.json";
constexpr std::streamoff kMaxLocalCatalog = 64 * 1024 * 1024;
constexpr std::size_t kMaxLocalScreens = 6;
constexpr std::string_view kLangegenCovers = "https://raw.githubusercontent.com/Langegen/switch-game-collection/main/covers/";
constexpr std::string_view kImageProxy = "https://wsrv.nl/?";

std::uint64_t ReadId(std::string_view text) {
    if(text.size() != 16) return 0;
    std::uint64_t id = 0;
    const char *end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, id, 16);
    return result.ec == std::errc{} && result.ptr == end ? id : 0;
}

std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == std::string_view::npos ? std::string_view{} : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

bool AsciiEqual(std::string_view a, std::string_view b) {
    if(a.size() != b.size()) return false;
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

std::string_view LocalGenre(std::string_view genre, bool portuguese) {
    static constexpr std::pair<std::string_view, std::string_view> labels[] = {
        {"Action", "Ação"}, {"Adventure", "Aventura"}, {"Arcade", "Arcade"}, {"Board Game", "Jogo de tabuleiro"},
        {"Education", "Educativo"}, {"Fighting", "Luta"}, {"Fitness", "Exercícios"}, {"Lifestyle", "Estilo de vida"},
        {"Music", "Música"}, {"Multiplayer", "Multijogador"}, {"Other", "Outros"}, {"Party", "Festa"},
        {"Platformer", "Plataforma"}, {"Puzzle", "Quebra-cabeça"}, {"Racing", "Corrida"}, {"Role-Playing", "RPG"},
        {"Shooter", "Tiro"}, {"Simulation", "Simulação"}, {"Sports", "Esportes"}, {"Strategy", "Estratégia"},
        {"Utility", "Utilitário"},
    };
    for(const auto &[en, pt] : labels) {
        if(AsciiEqual(genre, en) || AsciiEqual(genre, pt)) return portuguese ? pt : en;
    }
    return genre;
}

std::string LocalGenres(std::string_view text, bool portuguese) {
    std::vector<std::string_view> seen;
    std::string out;
    while(!text.empty()) {
        const auto comma = text.find(',');
        const auto genre = LocalGenre(Trim(text.substr(0, comma)), portuguese);
        if(!genre.empty() && std::find(seen.begin(), seen.end(), genre) == seen.end()) {
            seen.push_back(genre);
            if(!out.empty()) out += ", ";
            out += genre;
        }
        if(comma == std::string_view::npos) break;
        text.remove_prefix(comma + 1);
    }
    return out;
}

bool IsHex(unsigned char ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

bool ImageExtension(std::string_view ext) {
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".webp";
}

std::string NintendoImage(std::string_view file) {
    const auto dot = file.find('.');
    if((dot != 32 && dot != 64) || !ImageExtension(file.substr(dot))) return {};
    if(!std::all_of(file.begin(), file.begin() + dot, IsHex)) return {};
    return std::string(kGameCoverCdn) + std::string(file);
}

std::string PublicMedia(std::string_view url, bool allow_langegen) {
    const auto nintendo = [](std::string_view candidate) -> std::string {
        constexpr std::string_view host = kGameCoverCdn;
        if(!candidate.starts_with(host)) return {};
        return NintendoImage(candidate.substr(host.size()));
    };
    if(url.starts_with(kGameCoverCdn)) return nintendo(url);
    if(url.starts_with(kImageProxy)) {
        // The optional source wraps some eShop images. Use only the original
        // public Nintendo CDN URL, without forwarding a request to the proxy.
        auto args = url.substr(kImageProxy.size());
        while(!args.empty()) {
            const auto amp = args.find('&');
            const auto arg = args.substr(0, amp);
            if(arg.starts_with("url=")) return nintendo(Unescape(std::string(arg.substr(4))));
            if(amp == std::string_view::npos) break;
            args.remove_prefix(amp + 1);
        }
    }
    if(allow_langegen && url.starts_with(kLangegenCovers)) {
        const auto file = url.substr(kLangegenCovers.size());
        const auto dot = file.find('.');
        const auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
        if(dot > 0 && dot <= 12 && ImageExtension(file.substr(dot)) && std::all_of(file.begin(), file.begin() + dot, digit))
            return std::string(url);
    }
    return {};
}

bool SplitRow(std::string_view text, std::array<std::string_view, 8> &row) {
    for(std::size_t i = 0; i + 1 < row.size(); ++i) {
        const auto tab = text.find('\t');
        if(tab == std::string_view::npos) { row[i] = text; return true; }
        row[i] = text.substr(0, tab);
        text.remove_prefix(tab + 1);
    }
    row.back() = text;
    return text.find('\t') == std::string_view::npos;
}

MetadataTable ReadSnapshot(bool portuguese) {
    MetadataTable records;
    std::vector<char> buffer(256 * 1024);  // before |input|, which uses it until the end
    std::ifstream input;
    input.rdbuf()->pubsetbuf(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    input.open(kSnapshot);
    for(std::string line; std::getline(input, line);) {
        if(line.empty() || line.front() == '#') continue;
        if(line.ends_with('\r')) line.pop_back();
        std::array<std::string_view, 8> fields{};
        if(!SplitRow(line, fields)) continue;
        const auto id = ReadId(fields[0]);
        if(id == 0) continue;

        const std::size_t local = portuguese ? 1 : 3;
        const std::size_t alternate = portuguese ? 3 : 1;
        GameMetadata game;
        game.name = fields[local].empty() ? fields[alternate] : fields[local];
        game.genre = LocalGenres(fields[local + 1].empty() ? fields[alternate + 1] : fields[local + 1], portuguese);
        game.banner = NintendoImage(fields[5]);
        for(std::size_t i = 6; i < fields.size(); ++i) {
            auto image = NintendoImage(fields[i]);
            if(!image.empty() && std::find(game.screenshots.begin(), game.screenshots.end(), image) == game.screenshots.end())
                game.screenshots.push_back(std::move(image));
        }
        if(!game.name.empty() || !game.genre.empty() || !game.banner.empty() || !game.screenshots.empty())
            records.emplace(id, std::move(game));
    }
    return records;
}

std::string_view Field(const json &row, const char *key) {
    const auto value = row.find(key);
    if(value == row.end() || !value->is_string()) return {};
    return Trim(value->get_ref<const std::string &>());
}

std::string LimitedText(std::string_view text, std::size_t max_bytes) {
    if(text.size() <= max_bytes) return std::string(text);
    while(max_bytes > 0 && (static_cast<unsigned char>(text[max_bytes]) & 0xC0) == 0x80) --max_bytes;
    return std::string(Trim(text.substr(0, max_bytes)));
}

void MergeUserMetadata(GameMetadata &game, GameMetadata &&extra) {
    if(game.name.empty()) game.name = std::move(extra.name);
    if(game.genre.empty()) game.genre = std::move(extra.genre);
    if(game.description.empty()) game.description = std::move(extra.description);
    if(game.publisher.empty()) game.publisher = std::move(extra.publisher);
    if(game.icon.empty()) game.icon = std::move(extra.icon);
    if(!extra.screenshots.empty()) game.screenshots = std::move(extra.screenshots);
}

void ReadLocalRow(const json &row, MetadataTable &records) {
    const auto id = ReadId(Field(row, "title_id"));
    if(id == 0) return;
    GameMetadata game;
    game.name = LimitedText(Field(row, "title"), 512);
    game.genre = LocalGenres(LimitedText(Field(row, "genre"), 256), true);
    game.description = LimitedText(Field(row, "description"), 4096);
    game.publisher = LimitedText(Field(row, "publisher"), 256);
    game.icon = PublicMedia(Field(row, "cover"), true);
    if(const auto images = row.find("screenshots"); images != row.end() && images->is_array()) {
        for(const auto &value : *images) {
            if(!value.is_string()) continue;
            auto image = PublicMedia(Trim(value.get_ref<const std::string &>()), false);
            if(image.empty() || std::find(game.screenshots.begin(), game.screenshots.end(), image) != game.screenshots.end()) continue;
            game.screenshots.push_back(std::move(image));
            if(game.screenshots.size() == kMaxLocalScreens) break;
        }
    }
    if(game.name.empty() && game.genre.empty() && game.description.empty() && game.publisher.empty() && game.icon.empty() && game.screenshots.empty()) return;
    const auto [it, inserted] = records.try_emplace(id, std::move(game));
    if(!inserted) MergeUserMetadata(it->second, std::move(game));
}

MetadataTable ReadLocalCatalog() {
    std::ifstream input(kPortugueseCatalog, std::ios::binary | std::ios::ate);
    if(!input) return {};
    const auto size = input.tellg();
    if(size < 2 || size > kMaxLocalCatalog) return {};
    input.seekg(0);

    MetadataTable records;
    bool root_is_array = false;
    const auto read = [&](int depth, json::parse_event_t event, json &value) {
        using Event = json::parse_event_t;
        if(depth == 0 && event == Event::array_start) root_is_array = true;
        if(!root_is_array) return false;
        if(depth == 1 && (event == Event::array_start || event == Event::value)) return false;
        if(depth == 2 && event == Event::key) {
            const auto &key = value.get_ref<const std::string &>();
            return key == "title_id" || key == "title" || key == "genre" || key == "description" ||
                   key == "publisher" || key == "cover" || key == "screenshots";
        }
        if(depth == 1 && event == Event::object_end) {
            ReadLocalRow(value, records);
            return false;  // keep only the compact record, not the original array
        }
        return true;
    };
    const auto parsed = json::parse(input, read, false);
    if(parsed.is_discarded() || !root_is_array) return {};
    return records;
}

MetadataTable ReadPortuguese() {
    auto result = ReadSnapshot(true);
    auto local = ReadLocalCatalog();
    for(auto &[id, game] : local) {
        const auto [it, inserted] = result.try_emplace(id, std::move(game));
        if(!inserted) MergeUserMetadata(it->second, std::move(game));
    }
    return result;
}

// One language at a time: each table takes some 25 MB.
// Not chosen by who asks: work begun before a change would bring the other one back,
// again and again.
std::atomic<bool> g_portuguese{false};

std::shared_ptr<const MetadataTable> CurrentTable() {
    static std::mutex mtx;
    static std::shared_ptr<const MetadataTable> table;
    static bool is_portuguese = false;
    std::lock_guard<std::mutex> lk(mtx);
    const bool portuguese = g_portuguese.load();
    if(!table || is_portuguese != portuguese) {
        table.reset();  // before the other one is read
        table = std::make_shared<const MetadataTable>(portuguese ? ReadPortuguese() : ReadSnapshot(false));
        is_portuguese = portuguese;
    }
    return table;
}

}

void SetMetadataLanguage(bool portuguese) { g_portuguese.store(portuguese); }

std::shared_ptr<const GameMetadata> OfflineGameMetadata(std::uint64_t id) {
    if(id == 0) return nullptr;
    const auto records = CurrentTable();
    const auto result = records->find(id);
    return result == records->end() ? nullptr : std::shared_ptr<const GameMetadata>(records, &result->second);
}

}
