#include <catalog/GameMetadata.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <memory>
#include <mutex>
#include <array>
#include <fstream>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include <catalog/IdTable.hpp>
#include <catalog/IndexParser.hpp>

namespace pinx::catalog {
namespace {

using json = nlohmann::json;
using MetadataTable = std::unordered_map<std::uint64_t, GameMetadata>;

constexpr char kSnapshot[] = "romfs:/game-metadata.tsv";
constexpr char kScores[] = "romfs:/game-scores.tsv";
constexpr char kPortScores[] = "romfs:/port-scores.tsv";
constexpr char kPortugueseCatalog[] = "sdmc:/switch/NewBrew/PT_BR_catalog.json";
constexpr std::streamoff kMaxLocalCatalog = 64 * 1024 * 1024;
constexpr std::size_t kMaxLocalScreens = 6;
constexpr std::string_view kLangegenCovers = "https://raw.githubusercontent.com/Langegen/switch-game-collection/main/covers/";
constexpr std::string_view kImageProxy = "https://wsrv.nl/?";

std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == std::string_view::npos ? std::string_view{} : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

bool AsciiEqual(std::string_view a, std::string_view b) {
    if(a.size() != b.size()) return false;
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

std::string_view LocalGenre(std::string_view genre, Language language) {
    static constexpr std::array<std::string_view, 3> labels[] = {  // in the order of Language
        {"Action", "Ação", "Acción"}, {"Adventure", "Aventura", "Aventura"}, {"Arcade", "Arcade", "Arcade"}, {"Board Game", "Jogo de tabuleiro", "Juego de mesa"},
        {"Education", "Educativo", "Educativo"}, {"Fighting", "Luta", "Lucha"}, {"Fitness", "Exercícios", "Ejercicio"}, {"Lifestyle", "Estilo de vida", "Estilo de vida"},
        {"Music", "Música", "Música"}, {"Multiplayer", "Multijogador", "Multijugador"}, {"Other", "Outros", "Otros"}, {"Party", "Festa", "Fiesta"},
        {"Platformer", "Plataforma", "Plataformas"}, {"Puzzle", "Quebra-cabeça", "Rompecabezas"}, {"Racing", "Corrida", "Carreras"}, {"Role-Playing", "RPG", "RPG"},
        {"Shooter", "Tiro", "Disparos"}, {"Simulation", "Simulação", "Simulación"}, {"Sports", "Esportes", "Deportes"}, {"Strategy", "Estratégia", "Estrategia"},
        {"Utility", "Utilitário", "Utilidades"}, {"First-Person Shooter", "Tiro em primeira pessoa", "Disparos en primera persona"},
        {"Training", "Treinamento", "Entrenamiento"}, {"Communication", "Comunicação", "Comunicación"}, {"Video", "Vídeo", "Vídeo"}, {"Updates", "Atualizações", "Actualizaciones"},
    };
    // As the Brazilian and the Japanese eShop call them, and what is the same by another name.
    static constexpr std::pair<std::string_view, std::string_view> also[] = {{"Esporte", "Sports"}, {"Grupo", "Party"}, {"Tabuleiro", "Board Game"}, {"Tiro em primeira pessoa (FPS)", "First-Person Shooter"},
        {"Ferramentas de comunicação", "Communication"}, {"Aprendizagem", "Education"}, {"Study", "Education"}, {"Praticidade", "Utility"}, {"Practical", "Utility"},
        {"アドベンチャー", "Adventure"}, {"アクション", "Action"}, {"パズル", "Puzzle"}, {"ロールプレイング", "Role-Playing"}, {"シミュレーション", "Simulation"}, {"アーケード", "Arcade"}, {"パーティー", "Party"},
        {"実用", "Utility"}, {"学習", "Education"}, {"その他", "Other"}, {"トレーニング", "Training"}, {"シューティング", "Shooter"}, {"ストラテジー", "Strategy"}, {"テーブル", "Board Game"},
        {"スポーツ", "Sports"}, {"コミュニケーション", "Communication"}, {"レース", "Racing"}, {"格闘", "Fighting"}, {"音楽", "Music"}};
    for(const auto &[name, known] : also) if(AsciiEqual(genre, name)) genre = known;
    for(const auto &names : labels)
        if(std::any_of(names.begin(), names.end(), [&](std::string_view n) { return AsciiEqual(genre, n); })) return names[static_cast<std::size_t>(language)];
    return genre;
}

}

std::string LocalGenres(std::string_view text, Language language) {
    std::vector<std::string_view> seen;
    std::string out;
    while(!text.empty()) {
        const auto comma = text.find(',');
        const auto genre = LocalGenre(Trim(text.substr(0, comma)), language);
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

namespace {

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

// Name and genres in Portuguese and in English, the banner and two screenshots.
using Row = std::array<std::string_view, 7>;

bool SplitRow(std::string_view text, Row &row) {
    for(std::size_t i = 0; i + 1 < row.size(); ++i) {
        const auto tab = text.find('\t');
        if(tab == std::string_view::npos) { row[i] = text; return true; }
        row[i] = text.substr(0, tab);
        text.remove_prefix(tab + 1);
    }
    row.back() = text;
    return text.find('\t') == std::string_view::npos;
}

bool Empty(const GameMetadata &g) {
    return g.name.empty() && g.genre.empty() && g.description.empty() && g.publisher.empty() && g.icon.empty() && g.banner.empty() && g.screenshots.empty();
}

GameMetadata FromSnapshot(std::uint64_t id, Language language, bool images) {
    static const IdTable table(kSnapshot);  // in Portuguese and in English
    GameMetadata game;
    Row fields{};
    if(!SplitRow(table.Find(id), fields)) return game;
    const bool portuguese = language == Language::Portuguese;
    const std::size_t local = portuguese ? 0 : 2, alternate = portuguese ? 2 : 0;
    game.name = fields[local].empty() ? fields[alternate] : fields[local];
    game.genre = LocalGenres(fields[local + 1].empty() ? fields[alternate + 1] : fields[local + 1], language);
    if(!images) return game;
    game.banner = NintendoImage(fields[4]);
    for(std::size_t i = 5; i < fields.size(); ++i) {
        auto image = NintendoImage(fields[i]);
        if(!image.empty() && std::find(game.screenshots.begin(), game.screenshots.end(), image) == game.screenshots.end())
            game.screenshots.push_back(std::move(image));
    }
    return game;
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

void MergeUserMetadata(GameMetadata &game, GameMetadata extra) {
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
    game.genre = LocalGenres(LimitedText(Field(row, "genre"), 256), Language::Portuguese);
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
    if(Empty(game)) return;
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

// Not chosen by who asks: work begun before a change of language would bring the other
// one back, again and again.
std::atomic<Language> g_language{Language::English};

// The optional catalog, only in Portuguese; null in the others.
std::shared_ptr<const MetadataTable> LocalCatalog(bool portuguese) {
    static std::mutex mtx;
    static std::shared_ptr<const MetadataTable> table;
    std::lock_guard<std::mutex> lk(mtx);
    if(!portuguese) table.reset();
    else if(!table) table = std::make_shared<const MetadataTable>(ReadLocalCatalog());
    return table;
}

// The score and, of another version, its platform.
CriticScore ReadScore(std::string_view row) {
    const auto tab = std::min(row.find('\t'), row.size());
    CriticScore score;
    const auto read = std::from_chars(row.data(), row.data() + tab, score.value);
    if(read.ec != std::errc{} || read.ptr != row.data() + tab || score.value < 1 || score.value > 100) return {};
    if(tab < row.size()) score.platform = row.substr(tab + 1);
    return score;
}

// The letters and digits of a name, up to what the store adds in brackets, as in "Blur (Port)".
// |port-scores.tsv| has the names like this.
std::string PlainName(std::string_view name) {
    std::string out;
    for(const char ch : name.substr(0, name.find_first_of("([", 1))) {
        if(ch >= 'A' && ch <= 'Z') out += static_cast<char>(ch + ('a' - 'A'));
        else if((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) out += ch;
        else if(ch == '&') out += "and";
    }
    return out;
}

}

Language LanguageOf(const std::string &code) { return code == "pt-BR" ? Language::Portuguese : code == "es" ? Language::Spanish : Language::English; }
const char *ShortCode(Language language) { return language == Language::Portuguese ? "pt" : language == Language::Spanish ? "es" : "en"; }

void SetMetadataLanguage(Language language) { g_language.store(language); }
Language MetadataLanguage() { return g_language.load(); }
const char *UserMetadataPath() { return kPortugueseCatalog; }

CriticScore CriticScoreOf(std::uint64_t base_id) {
    static const IdTable table(kScores);  // the score and, of another version, its platform
    return ReadScore(table.Find(base_id));
}

CriticScore PortScoreOf(std::string_view name) {
    static const auto table = [] {
        std::unordered_map<std::string, std::string> rows;
        std::ifstream in(kPortScores, std::ios::binary);
        for(std::string line; std::getline(in, line);)
            if(const auto tab = line.find('\t'); tab != std::string::npos && tab > 0) rows.emplace(line.substr(0, tab), line.substr(tab + 1));
        return rows;
    }();
    const auto it = table.find(PlainName(name));
    return it == table.end() ? CriticScore{} : ReadScore(it->second);
}

std::shared_ptr<const GameMetadata> OfflineGameMetadata(std::uint64_t id, bool images) {
    if(id == 0) return nullptr;
    const Language language = g_language.load();
    GameMetadata game = FromSnapshot(id, language, images);
    if(const auto local = LocalCatalog(language == Language::Portuguese)) {
        if(const auto mine = local->find(id); mine != local->end()) MergeUserMetadata(game, mine->second);
    }
    return Empty(game) ? nullptr : std::make_shared<const GameMetadata>(std::move(game));
}

}
