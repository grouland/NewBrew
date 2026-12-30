#include <ui/CatalogStore.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <ctime>
#include <sys/stat.h>
#include <fstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <app/I18n.hpp>
#include <catalog/IndexCache.hpp>
#include <catalog/IndexParser.hpp>
#include <catalog/GameMetadata.hpp>
#include <catalog/TinfoilDecryptor.hpp>
#include <install/ArchiveInstaller.hpp>
#include <net/HttpClient.hpp>
#include <ui/EntryPack.hpp>
#include <ui/Motion.hpp>

namespace pinx::ui {
namespace {

constexpr std::size_t kStack = 2 * 1024 * 1024;
constexpr std::size_t kMaxScan = 80;  // folders of each tab the search opens by itself

// Indexes read at a time. As an applet there is little memory for them.
std::size_t MaxRunning() {
    static const auto type = appletGetAppletType();
    return type == AppletType_Application || type == AppletType_SystemApplication ? 4 : 2;
}

std::string PrettyFolder(const std::string &raw) {
    std::string s = Unescape(raw);
    for(const char *ext : {".json", ".tfl"}) {
        const std::string e = ext;
        if(s.size() > e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0) s.erase(s.size() - e.size());
    }
    return s;
}

std::vector<std::string> SplitGenres(const std::string &genre) {
    std::vector<std::string> out;
    std::size_t from = 0;
    while(from <= genre.size()) {
        std::size_t to = genre.find(',', from);
        if(to == std::string::npos) to = genre.size();
        std::size_t a = from, b = to;
        while(a < b && std::isspace(static_cast<unsigned char>(genre[a]))) ++a;
        while(b > a && std::isspace(static_cast<unsigned char>(genre[b - 1]))) --b;
        if(b > a) {
            std::string g = genre.substr(a, b - a);
            if(std::find(out.begin(), out.end(), g) == out.end()) out.push_back(std::move(g));
        }
        from = to + 1;
    }
    return out;
}

std::string GameTdbPath() { return pinx::app::Config::Dir() + "/gametdb.tsv"; }

std::string GameTdbCover(std::uint64_t id) {
    static const auto codes = [] {
        std::unordered_map<std::uint64_t, std::string> out;
        std::ifstream file(GameTdbPath());
        for(std::string line; std::getline(file, line);) {
            if(line.ends_with('\r')) line.pop_back();
            if(line.size() != 22 || line[16] != '\t') continue;
            std::uint64_t key = 0;
            const char *end = line.data() + 16;
            const auto parsed = std::from_chars(line.data(), end, key, 16);
            if(parsed.ec != std::errc{} || parsed.ptr != end || (key >> 56) != 1) continue;
            const auto valid = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
            if(std::all_of(line.begin() + 17, line.end(), valid)) out.emplace(key, line.substr(17));
        }
        return out;
    }();
    const auto found = codes.find(id);
    return found == codes.end() ? "" : "https://art.gametdb.com/switch/coverHQ/US/" + found->second + ".jpg";
}

std::string_view ReleaseRegion(const Entry &e);
void SetScore(Entry &e, const pinx::catalog::CriticScore &score) {
    e.score          = static_cast<std::uint8_t>(score.value);
    e.score_platform = score.platform;
}
void FillFamily(Entry &e);

EntryRef MakeEntry(const pinx::catalog::CatalogItem &item, Source source, const std::string &catalog) {
    auto e = std::make_shared<Entry>();
    e->is_directory = item.kind == pinx::catalog::EntryKind::Directory;
    e->name_from_filename = item.name_from_filename;
    const std::string original_name = e->is_directory ? PrettyFolder(item.name) : item.name_from_filename ? Unescape(item.filename) : item.name;
    e->name = item.name_from_filename ? pinx::catalog::PackageTitle(original_name, item.format) : original_name;
    if(e->name != original_name) e->storage_title = original_name;
    e->url          = item.url;
    e->icon_url     = item.icon_url;
    e->filename     = item.filename.empty() ? item.name : item.filename;
    e->format       = item.format;
    e->version      = item.version;
    e->sha256       = item.sha256;
    e->size         = item.size;
    e->title_id     = item.title_id;
    e->size_authoritative = item.size_authoritative;
    e->description  = item.description;
    e->notes        = item.notes;
    e->changes      = item.changes;
    e->publisher    = item.publisher;
    e->region       = item.region;
    e->genre        = item.genre;
    e->ported_from  = item.ported_from;
    e->release_date = item.release_date;
    e->headers      = item.headers;
    e->source       = source;
    e->is_installable = !e->is_directory &&
        (e->format == "nsp" || e->format == "nsz" || e->format == "xci" || e->format == "xcz");
    if(e->is_installable && (e->title_id >> 56) == 1) {
        const auto id = e->title_id;
        const auto exact = pinx::catalog::OfflineGameMetadata(id, false);
        const auto suffix = id & 0xFFF;
        const auto base = suffix == 0x800 ? id ^ 0x800 : suffix > 0 && suffix < 0x800 ? (id ^ 0x1000) & ~0xFFFULL : id;
        const auto base_meta = base != id ? pinx::catalog::OfflineGameMetadata(base, false) : nullptr;
        const auto metadata = exact && !exact->genre.empty() ? exact : base_meta;
        if(exact && e->name_from_filename && !exact->name.empty() && !(id & 0x1FFF)) e->name = exact->name;
        if(metadata && e->genre.empty() && !metadata->genre.empty()) {
            e->genre = metadata->genre;
            e->genre_is_fallback = true;
        }
        if(e->icon_url.empty()) {
            if(exact) e->icon_url = exact->icon;
            if(e->icon_url.empty() && base_meta) e->icon_url = base_meta->icon;
            if(e->icon_url.empty()) e->icon_url = pinx::catalog::GameCoverUrl(id);
            e->icon_is_fallback = true;
            e->alternate_icon_url = GameTdbCover(base);
        }
        // The ID, which is not sent, lets CoverStore look elsewhere for an icon that does not
        // come, also for one the store gave. Alone, there is only elsewhere.
        if(e->icon_url.empty() || e->icon_url.starts_with("http")) {
            char tail[24];
            std::snprintf(tail, sizeof(tail), "#%016llX", static_cast<unsigned long long>(base));
            e->icon_url = e->icon_url.substr(0, e->icon_url.find('#')) + tail;
        }
        if(e->name != original_name) e->storage_title = original_name;
        if(e->region.empty()) e->region = ReleaseRegion(*e);
        FillScore(*e, base);
    }
    if(source == Source::Ports) SetScore(*e, pinx::catalog::PortScoreOf(e->name));
    e->genres = SplitGenres(e->genre);
    e->key    = Fold(e->name);
    e->hay    = Fold(e->publisher + "\n" + e->genre + "\n" + e->ported_from);
    e->catalog    = catalog;
    e->match_id   = e->title_id ? e->title_id : pinx::catalog::FindTitleId(Unescape(e->filename));
    e->match_name = e->storage_title.empty() ? e->key : Fold(e->storage_title);
    const std::string ext = "." + e->format;
    if(ext.size() > 1 && e->match_name.size() > ext.size() && e->match_name.ends_with(ext))
        e->match_name.erase(e->match_name.size() - ext.size());
    // Where it is, or will be, on the card: tells that it is already there.
    const std::string low = Fold(item.binary);
    if(low.ends_with(".nro")) e->binary = low.substr(std::min(low.find_first_not_of('/'), low.size()));
    else if(e->format == "nro") e->binary = Fold(pinx::install::NroPlace(e->filename));
    FillFamily(*e);
    return e;
}

EntryRef MergeGroup(const std::vector<EntryRef> &group) {
    if(group.size() == 1) return group.front();
    auto m = std::make_shared<Entry>(*group.front());
    bool changed = false;
    for(const auto &o : group) {
        if(m->name_from_filename && !o->name_from_filename && !o->name.empty()) {
            m->name = o->name;
            m->name_from_filename = false;
            m->storage_title.clear();
            changed = true;
        }
        for(const auto field : {&Entry::publisher, &Entry::ported_from})
            if(((*m).*field).empty() && !((*o).*field).empty()) { (*m).*field = (*o).*field; changed = true; }
        if(!o->genre.empty() && (m->genre.empty() || (m->genre_is_fallback && !o->genre_is_fallback))) {
            m->genre = o->genre;
            m->genre_is_fallback = o->genre_is_fallback;
            changed = true;
        }
        if(!o->icon_url.empty() && (m->icon_url.empty() || (m->icon_is_fallback && !o->icon_is_fallback))) {
            m->icon_url = o->icon_url;
            m->icon_is_fallback = o->icon_is_fallback;
            m->alternate_icon_url = o->alternate_icon_url;
        }
        for(const auto field : {&Entry::description, &Entry::notes, &Entry::changes, &Entry::region})
            if(((*m).*field).empty()) (*m).*field = (*o).*field;
        if(m->size == 0) m->size = o->size;
        if(m->release_date == 0) m->release_date = o->release_date;
        if(m->score == 0) { m->score = o->score; m->score_platform = o->score_platform; }
    }
    if(changed) {
        m->genres = SplitGenres(m->genre);
        m->key    = Fold(m->name);
        m->hay    = Fold(m->publisher + "\n" + m->genre + "\n" + m->ported_from);
    }
    m->options = group;
    FillFamily(*m);
    return m;
}

// Joins the files that are the same item: same title ID or, for a file without
// one, same name. The options keep the order of |raw|.
std::vector<EntryRef> MergeExactFiles(const std::vector<EntryRef> &raw) {
    constexpr std::size_t kSeveral = static_cast<std::size_t>(-1);
    std::vector<std::vector<EntryRef>> groups;
    std::unordered_set<std::string_view> urls;
    std::unordered_map<std::uint64_t, std::size_t> by_id;
    std::unordered_map<std::string_view, std::size_t> id_name, plain_name;
    urls.reserve(raw.size());
    groups.reserve(raw.size());

    for(const auto &e : raw) {
        if(!e->match_id || !urls.insert(e->url).second) continue;
        const auto [it, fresh] = by_id.try_emplace(e->match_id, groups.size());
        if(fresh) groups.emplace_back();
        groups[it->second].push_back(e);
        const auto [name, first] = id_name.try_emplace(e->match_name, it->second);
        if(!first && name->second != it->second) name->second = kSeveral;
    }
    for(const auto &e : raw) {
        if(e->match_id || !urls.insert(e->url).second) continue;
        // A name shared by several title IDs does not tell which one this is.
        if(const auto it = id_name.find(e->match_name); it != id_name.end() && it->second != kSeveral) {
            groups[it->second].push_back(e);
            continue;
        }
        const auto [it, fresh] = plain_name.try_emplace(e->match_name, groups.size());
        if(fresh) groups.emplace_back();
        groups[it->second].push_back(e);
    }

    std::vector<EntryRef> out;
    out.reserve(groups.size());
    for(const auto &g : groups) out.push_back(MergeGroup(g));
    return out;
}

enum class Content { Other, Base, Dlc, Update };

Content ContentType(const Entry &e) {
    if(!e.is_installable || (e.match_id >> 56) != 1) return Content::Other;
    const auto suffix = e.match_id & 0x1FFF;
    if(suffix == 0) return Content::Base;
    if(suffix == 0x800) return Content::Update;
    if(suffix > 0x1000) return Content::Dlc;
    return Content::Other;
}

bool LocaleTag(std::string_view tag) {
    for(const std::string_view code : {"us", "usa", "eu", "eur", "jp", "jpn", "world", "asia", "as", "kr", "kor", "br",
                                      "en", "eng", "en-us", "en-gb", "ja", "japanese", "english", "es", "esp", "pt", "pt-br",
                                      "fr", "fra", "de", "ger", "it", "ita", "zh", "zh-hant", "zh-hans", "korean", "multi"})
        if(tag == code) return true;
    return false;
}

std::string_view RegionTag(std::string_view tag) {
    if(tag == "us" || tag == "usa" || tag == "north america") return "US";
    if(tag == "eu" || tag == "eur" || tag == "europe") return "EU";
    if(tag == "jp" || tag == "jpn" || tag == "japan") return "JP";
    if(tag == "kr" || tag == "kor" || tag == "korea") return "KR";
    if(tag == "as" || tag == "asia") return "AS";
    if(tag == "br" || tag == "bra" || tag == "brazil") return "BR";
    if(tag == "world" || tag == "global") return "World";
    return "";
}

std::string_view ReleaseRegion(const Entry &e) {
    if(const auto region = RegionTag(Fold(e.region)); !region.empty()) return region;
    for(const auto &original : {Fold(e.name), Fold(e.storage_title.empty() ? Unescape(e.filename) : e.storage_title)}) {
        for(std::size_t i = 0; i < original.size(); ++i) {
            const char close = original[i] == '[' ? ']' : original[i] == '(' ? ')' : '\0';
            if(!close) continue;
            const auto end = original.find(close, i + 1);
            if(end == std::string::npos) continue;
            if(const auto region = RegionTag(std::string_view(original).substr(i + 1, end - i - 1)); !region.empty()) return region;
            i = end;
        }
    }
    return "";
}

std::string FamilyName(const std::string &title) {
    const std::string folded = Fold(title);
    std::string name;
    name.reserve(folded.size());
    std::size_t i = 0;
    while(i < folded.size()) {
        const auto c = static_cast<unsigned char>(folded[i]);
        if(const auto mark = std::string_view(folded).substr(i); mark.starts_with("™") || mark.starts_with("®") || mark.starts_with("©")) {
            i += mark.starts_with("™") ? 3 : 2;
            continue;
        }
        if(std::isspace(c)) {
            if(!name.empty() && name.back() != ' ') name += ' ';
        } else name += static_cast<char>(c);
        ++i;
    }

    while(!name.empty()) {
        if(name.back() == ' ') { name.pop_back(); continue; }
        char open = name.back() == ']' ? '[' : name.back() == ')' ? '(' : '\0';
        if(!open) break;
        const auto start = name.find_last_of(open);
        if(start == std::string::npos) break;
        const auto tag = std::string_view(name).substr(start + 1, name.size() - start - 2);
        if(!LocaleTag(tag) && RegionTag(tag).empty()) break;
        name.erase(start);
    }
    return name;
}

// A metadata service can give a demo or special edition the same name as the
// standard game. Keep recognizable edition terms from the actual package.
unsigned Edition(const Entry &e) {
    const auto original = Fold(e.storage_title.empty() ? e.name : e.storage_title);
    unsigned bits = 0, position = 0;
    for(const std::string_view modifier : {"demo", "trial", "deluxe", "ultimate", "remaster", "remake", "definitive",
                                          "complete", "collection", "bundle", "gold edition", "premium edition",
                                          "enhanced edition", "special edition", "anniversary edition", "体験版"}) {
        const auto pos = original.find(modifier);
        if(pos != std::string::npos) {
            const auto letter = [](unsigned char c) { return c < 0x80 && std::isalnum(c); };
            const bool left = pos == 0 || !letter(original[pos - 1]);
            const bool right = pos + modifier.size() == original.size() || !letter(original[pos + modifier.size()]);
            if(left && (right || modifier == "remaster")) bits |= 1u << position;
        }
        ++position;
    }
    return bits;
}

void FillFamily(Entry &e) {
    if(ContentType(e) != Content::Base) return;
    e.family           = FamilyName(e.name);
    e.family_publisher = Fold(e.publisher);
    e.family_edition   = Edition(e);
    e.family_region    = ReleaseRegion(e);
}

std::vector<EntryRef> MergeFiles(const std::vector<EntryRef> &raw) {
    const auto items = MergeExactFiles(raw);
    struct Family {
        std::vector<EntryRef> bases, dlcs, updates;
        std::vector<std::string_view> regions;
        std::string publisher;
        unsigned edition = 0;
    };
    std::vector<Family> families;
    std::unordered_map<std::string_view, std::vector<std::size_t>> by_name;
    std::unordered_map<std::uint64_t, std::size_t> by_base_id;
    families.reserve(items.size());
    for(const auto &e : items) {
        const auto type = ContentType(*e);
        if(type == Content::Dlc || type == Content::Update) continue;
        if(type == Content::Other) {
            families.push_back({{e}, {}, {}, {}, "", 0});
            continue;
        }

        const std::string_view title = e->family, region = e->family_region;
        const std::string &publisher = e->family_publisher;
        const auto edition = e->family_edition;
        std::size_t group = families.size();
        auto &candidates = by_name[title];
        if(title.size() > 2 && !region.empty()) {
            for(const auto candidate : candidates) {
                const auto &f = families[candidate];
                if(edition != f.edition || (!publisher.empty() && !f.publisher.empty() && publisher != f.publisher))
                    continue;
                if(f.regions.empty() || std::find(f.regions.begin(), f.regions.end(), region) != f.regions.end()) continue;
                // No publisher cannot disambiguate two compatible homonyms.
                if(group != families.size()) { group = families.size(); break; }
                group = candidate;
            }
        }
        if(group == families.size()) {
            families.push_back({{}, {}, {}, {}, publisher, edition});
            candidates.push_back(group);
        }
        auto &family = families[group];
        if(family.publisher.empty()) family.publisher = publisher;
        if(!region.empty()) family.regions.push_back(region);
        family.bases.push_back(e);
        by_base_id.emplace(e->match_id, group);
    }

    for(const auto &e : items) {
        const auto type = ContentType(*e);
        if(type != Content::Dlc && type != Content::Update) continue;
        const auto it = by_base_id.find(e->match_id & ~0x1FFFULL);
        if(it == by_base_id.end()) continue;
        auto &family = families[it->second];
        (type == Content::Dlc ? family.dlcs : family.updates).push_back(e);
    }

    std::vector<EntryRef> out;
    out.reserve(families.size());
    for(auto &family : families) {
        if(family.bases.size() == 1 && family.dlcs.empty() && family.updates.empty()) {
            out.push_back(family.bases.front());
            continue;
        }
        auto game = std::make_shared<Entry>(*MergeGroup(family.bases));
        if(family.bases.size() > 1) {
            game->options.clear();
            for(const auto &base : family.bases) {
                if(base->options.empty()) game->options.push_back(base);
                else game->options.insert(game->options.end(), base->options.begin(), base->options.end());
            }
        }
        game->dlcs = std::move(family.dlcs);
        game->updates = std::move(family.updates);
        out.push_back(std::move(game));
    }
    return out;
}

// Folders with the same name become one.
std::vector<EntryRef> MergeFolders(const std::vector<EntryRef> &raw) {
    std::vector<std::vector<EntryRef>> groups;
    std::unordered_set<std::string_view> urls;
    std::unordered_map<std::string_view, std::size_t> by_name;
    for(const auto &e : raw) {
        if(!urls.insert(e->url).second) continue;
        const auto [it, fresh] = by_name.try_emplace(e->key, groups.size());
        if(fresh) groups.emplace_back();
        groups[it->second].push_back(e);
    }
    std::vector<EntryRef> out;
    for(const auto &g : groups) out.push_back(MergeGroup(g));
    return out;
}

std::string HostOf(const std::string &url) {
    const auto scheme = url.find("://");
    std::string host = scheme == std::string::npos ? url : url.substr(scheme + 3);
    host = host.substr(0, host.find_first_of("/?#"));
    if(const auto at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
    return host.empty() ? url : host;
}

}

std::optional<Source> ParseSource(const std::string &key) {
    for(const Source s : kSources) if(key == SourceKey(s)) return s;
    return std::nullopt;
}

bool SameItem(const Entry &a, const Entry &b) {
    if(a.url == b.url) return true;
    for(const auto &o : a.options) {
        if(o->url == b.url) return true;
        for(const auto &p : b.options) if(o->url == p->url) return true;
    }
    for(const auto &p : b.options) if(p->url == a.url) return true;
    return false;
}

void FillScore(Entry &e, std::uint64_t base_id) {
    SetScore(e, pinx::catalog::CriticScoreOf(base_id));
}

EntryRef WithOption(const Entry &item, const Entry &option) {
    auto e = std::make_shared<Entry>(item);
    e->url            = option.url;
    e->filename       = option.filename;
    e->format         = option.format;
    e->version        = option.version;
    e->sha256         = option.sha256;
    e->size           = option.size;
    e->title_id       = option.title_id;
    e->match_id       = option.match_id;
    e->match_name     = option.match_name;
    e->binary         = option.binary;
    e->changes        = option.changes;
    e->storage_title  = option.storage_title.empty() && item.name != option.name ? option.name : option.storage_title;
    e->region         = option.region;
    e->catalog        = option.catalog;
    e->headers        = option.headers;
    e->is_installable = option.is_installable;
    e->size_authoritative = option.size_authoritative;
    e->options.clear();
    e->dlcs.clear();
    e->updates.clear();
    return e;
}

std::string Fold(const std::string &s) {
    // Base letters of U+00C0..U+00FF; '*' keeps the original bytes.
    static constexpr char kLatin[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts"
                                     "aaaaaaaceeeeiiiidnooooo*ouuuuyty";
    std::string out;
    out.reserve(s.size());
    for(std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if(c == 0xC3 && i + 1 < s.size()) {
            const auto d = static_cast<unsigned char>(s[i + 1]);
            if(d >= 0x80 && d < 0xC0 && kLatin[d - 0x80] != '*') {
                out += kLatin[d - 0x80];
                ++i;
                continue;
            }
        }
        out += c < 0x80 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
    }
    return out;
}

struct CatalogStore::Job {
    Thread                   thread{};
    bool                     started = false;
    Turn                     turn = Turn::Normal;
    Source                   source;
    PartRef                  target;
    std::string              url, catalog, user;
    HeaderList               headers;
    bool                     from_card = false;  // what is kept is enough: the store is asked later
    std::string              etag, last_modified, digest;  // of what the target has
    pinx::catalog::GenreNames genres;  // translated here: the thread cannot call tr()
    std::optional<std::vector<pinx::net::Login>> logins;  // only of a try: see Try()
    std::atomic<bool>        cancel{false};
    std::atomic<bool>        done{false};
    std::atomic<std::uint64_t> got{0}, size{0};  // of the answer on the way

    // Written by the worker before |done|, read by the UI thread after it.
    bool                  kept = false;       // it came from the card
    bool                  unchanged = false;  // the target already has the same
    pinx::catalog::index_cache::Saved index;  // without the body
    Error                 error = Error::None;
    std::string           error_text, message;
    std::vector<EntryRef> folders, files;
    Tried                 tried;              // of a try, in the place of the items
};

namespace {

pinx::catalog::GenreNames TranslatedGenres() {
    pinx::catalog::GenreNames out;
    for(const char *g : {"game", "tool", "emu", "advanced", "theme", "concept", "legacy", "demo"}) out[g] = pinx::i18n::tr(std::string("genre.") + g);
    for(const char *g : {"_misc", "misc", "n/a", ""}) out[g] = pinx::i18n::tr("genre.other");
    return out;
}

std::vector<pinx::net::Login> LoginsOf(const pinx::app::Config &config) {
    std::vector<pinx::net::Login> out;
    for(const Source s : kSources)
        for(const auto &c : CatalogsOf(config, s)) if(c.enabled && (!c.username.empty() || !c.password.empty())) out.push_back({pinx::catalog::EscapeUrl(c.url), c.username, c.password});
    return out;
}

// All that MakeEntry uses besides the index: the app, its language and the files the user
// may have put on the card.
std::string ListStamp(const pinx::catalog::GenreNames &genres) {
    std::string all = std::to_string(kEntryPackFormat) + "\n" APP_VERSION "\n" + pinx::catalog::ShortCode(pinx::catalog::MetadataLanguage());
    for(const auto &[key, name] : genres) all += "\n" + key + "=" + name;
    for(const std::string &path : {GameTdbPath(), std::string(pinx::catalog::UserMetadataPath())}) {
        struct stat st{};
        if(stat(path.c_str(), &st) != 0) st = {};
        all += "\n" + std::to_string(st.st_size) + " " + std::to_string(st.st_mtime);
    }
    return pinx::catalog::index_cache::Digest(all);
}

}

CatalogStore::CatalogStore(const pinx::app::Config *config) : config_(config) {}
CatalogStore::~CatalogStore() { Stop(); }

void CatalogStore::Worker(void *arg) {
    namespace cache = pinx::catalog::index_cache;
    auto &job = *static_cast<Job *>(arg);
    const std::string stamp = ListStamp(job.genres);
    bool encrypted = false;
    const auto read = [&](std::string body, const std::string &base_url) {
        if(body.compare(0, 7, "TINFOIL") == 0) {
            encrypted = true;
            auto plain = pinx::catalog::TryTinfoilDecrypt(body);
            if(!plain) {
                job.error = Error::Locked;
                return;
            }
            body = std::move(*plain);
        }
        if(const auto start = body.find_first_not_of(" \t\r\n"); start != std::string::npos && body[start] == '<') {
            job.error = Error::Page;
            return;
        }
        const auto parsed = pinx::catalog::ParseIndex(body, base_url, job.genres, job.url);
        std::string().swap(body);
        if(!parsed.ok) {
            job.error      = Error::Invalid;
            job.error_text = parsed.error;
            return;
        }
        job.message = parsed.message;
        for(const auto &item : parsed.items) {
            if(job.cancel.load()) return;
            if(job.logins) {
                ++(item.kind == pinx::catalog::EntryKind::Directory ? job.tried.folders : job.tried.files);
                if(job.tried.names.size() < 5) job.tried.names.push_back(MakeEntry(item, job.source, job.catalog)->name);
                continue;
            }
            EntryRef e = MakeEntry(item, job.source, job.catalog);
            (e->is_directory ? job.folders : job.files).push_back(std::move(e));
        }
    };
    // The next time it opens with the items as they are now.
    const auto keep_list = [&] {
        // The language may have changed in the middle.
        if(encrypted || job.logins || job.error != Error::None || job.cancel.load() || ListStamp(job.genres) != stamp) return;
        try {
            EntryList list{job.message, job.folders, job.files};
            cache::SaveList(job.url, job.user, stamp, job.index.digest, PackEntries(list));
        }
        catch(const std::exception &) {}  // no memory for it: the index is there
    };
    const auto open_list = [&] {
        try {
            EntryList list;
            auto kept = cache::LoadList(job.url, job.user, stamp);
            if(!kept || !UnpackEntries(kept->bytes, job.source, job.catalog, list)) return false;
            job.index   = std::move(kept->index);
            job.message = std::move(list.message);
            job.folders = std::move(list.folders);
            job.files   = std::move(list.files);
            return true;
        }
        catch(const std::exception &) { return false; }
    };
    const auto run = [&] {
        if(job.from_card) {
            job.kept = open_list();
            if(job.kept) return;
            if(auto kept = cache::Load(job.url, job.user)) {
                read(std::move(kept->body), kept->base_url);
                kept->body.clear();
                job.index = std::move(*kept);
                job.kept  = job.error == Error::None;
                if(job.kept) keep_list();
                if(job.kept || job.cancel.load()) return;
                // This version does not read it any more.
                job.error = Error::None;
                job.error_text.clear();
            }
        }
        pinx::net::HttpOptions opts;
        opts.verify_tls         = false;
        opts.timeout_ms         = 120000;  // a big index on a slow network
        opts.stall_timeout_s    = 20;
        opts.body_limit         = 96 * 1024 * 1024;  // a few KB may unpack to more than there is
        opts.connect_timeout_ms = 8000;
        opts.logins             = job.logins;
        opts.extra_headers.push_back("Accept: application/json");
        if(job.headers) opts.extra_headers.insert(opts.extra_headers.end(), job.headers->begin(), job.headers->end());
        if(!job.etag.empty()) opts.extra_headers.push_back("If-None-Match: " + job.etag);
        if(!job.last_modified.empty()) opts.extra_headers.push_back("If-Modified-Since: " + job.last_modified);
        opts.cancel   = [&job] { return job.cancel.load(); };
        opts.progress = [&job](std::uint64_t got, std::uint64_t size) { job.got.store(got); job.size.store(size); };

        pinx::net::HttpResponse res = pinx::net::Get(job.url, opts);
        if(job.cancel.load()) return;
        const std::string &base_url = res.effective_url.empty() ? job.url : res.effective_url;
        if(!res.success) {
            if(res.status_code == 401) {
                job.error = Error::Login;
                if(!job.logins) cache::Remove(job.url, job.user);  // it is no longer for this user to see
            }
            else if(res.status_code == 403) job.error = Error::Forbidden;
            else job.error = res.no_host ? Error::NoHost : res.status_code >= 400 ? Error::Server : Error::Network;
            job.error_text = res.error;
            // The store may say why, in the index format.
            const auto start = res.body.find_first_not_of(" \t\r\n");
            if((job.error == Error::Login || job.error == Error::Forbidden) && start != std::string::npos && res.body[start] == '{') {
                const auto said = pinx::catalog::ParseIndex(res.body, base_url);
                if(!said.ok) job.error_text += " · " + said.error;
            }
            return;
        }
        if(job.logins) { read(std::move(res.body), base_url); return; }
        cache::Saved &now = job.index;
        now = {"", base_url, res.etag, res.last_modified, "", static_cast<std::uint64_t>(std::time(nullptr))};
        if(res.status_code != 304) now.digest = cache::Digest(res.body);
        // Most of the times it is the same: nothing to read, nothing to change on screen.
        if(!job.digest.empty() && (res.status_code == 304 || now.digest == job.digest)) {
            job.unchanged = true;
            cache::Touch(job.url, job.user, now.time);
            return;
        }
        now.body = std::move(res.body);
        std::string packed;
        try { packed = cache::Pack(now); }
        catch(const std::exception &) {}  // no memory for it: the store opens all the same
        read(std::exchange(now.body, {}), now.base_url);
        if(job.error == Error::None && !job.cancel.load()) {
            cache::Save(job.url, job.user, packed);
            keep_list();
        }
    };
    // An exception would end the app, and again on every start: the store stays in the list.
    try { run(); }
    catch(const std::exception &e) {
        job.folders.clear();
        job.files.clear();
        job.error      = Error::Invalid;
        job.error_text = e.what();
    }
    job.done.store(true);
}

void CatalogStore::Fetch(Source s, const PartRef &target, Turn turn) {
    auto job = std::make_unique<Job>();
    // What it has stays on screen meanwhile.
    if(target->state == State::Ready) {
        if(target->refreshing) return;
        target->refreshing = true;
        job->etag          = target->etag;
        job->last_modified = target->last_modified;
        job->digest        = target->digest;
    } else {
        target->state = State::Loading;
        target->error = Error::None;
        target->error_text.clear();
        job->from_card = true;
    }
    if(jobs_.empty()) round_ = round_done_ = 0;
    ++round_;
    job->source  = s;
    job->target  = target;
    job->url     = pinx::catalog::EscapeUrl(pinx::catalog::DirectUrl(target->url));
    job->catalog = target->catalog;
    job->user    = UserOf(s, target->catalog);
    job->headers = target->headers;
    job->genres = TranslatedGenres();
    job->turn = turn;
    const auto at = std::find_if(jobs_.begin(), jobs_.end(), [&](const auto &j) { return !j->started && j->turn < turn; });
    jobs_.insert(at, std::move(job));
}

bool CatalogStore::Start(Job &job, int core) {
    Result rc = threadCreate(&job.thread, Worker, &job, nullptr, kStack, 0x2D, core);
    if(R_FAILED(rc)) rc = threadCreate(&job.thread, Worker, &job, nullptr, kStack, 0x2D, -2);
    if(R_FAILED(rc)) return false;
    if(R_FAILED(threadStart(&job.thread))) { threadClose(&job.thread); return false; }
    return job.started = true;
}

void CatalogStore::Join(Job &job) {
    if(!job.started) return;
    threadWaitForExit(&job.thread);
    threadClose(&job.thread);
}

std::uint32_t CatalogStore::Try(Source s, const pinx::app::CatalogSource &store, const pinx::app::Config &with) {
    for(auto &job : tries_) job->cancel.store(true);
    const std::uint32_t id = tried_.id + 1;
    tried_ = {};
    tried_.id = id;
    if(tries_.size() >= 3) return 0;  // stores that do not answer: they take some seconds to leave
    auto job = std::make_unique<Job>();
    job->source  = s;
    job->url     = pinx::catalog::EscapeUrl(pinx::catalog::DirectUrl(store.url));
    job->catalog = store.url;
    job->genres  = TranslatedGenres();
    job->logins  = LoginsOf(with);
    if(!Start(*job, 1)) return 0;
    tries_.push_back(std::move(job));
    return id;
}

CatalogStore::Tried CatalogStore::LastTry() const {
    Tried out = tried_;
    if(!out.done && !tries_.empty()) out.got = tries_.back()->got.load();
    return out;
}

void CatalogStore::StartJobs() {
    round_done_ += std::erase_if(jobs_, [](const auto &j) { return !j->started && j->cancel.load(); });
    std::size_t running = static_cast<std::size_t>(std::count_if(jobs_.begin(), jobs_.end(), [](const auto &j) { return j->started; }));
    for(auto it = jobs_.begin(); it != jobs_.end();) {
        Job &job = **it;
        // Stores that do not answer never keep back what is on the card or what was asked for now.
        const std::size_t limit = MaxRunning() + (job.from_card || job.turn == Turn::First ? 2 : 0);
        if(job.started || running >= limit) { ++it; continue; }
        // Off the UI core when the process allows it, so parsing a big index does
        // not hold the frame. One on each of the others.
        if(!Start(job, 1 + static_cast<int>(running % 2))) {
            const Source  s      = job.source;
            const PartRef target = job.target;
            it = jobs_.erase(it);
            ++round_done_;
            if(target->refreshing) { target->refreshing = false; continue; }
            target->state = State::Error;
            target->error = Error::Thread;
            Update(s, target);
            continue;
        }
        ++running;
        ++it;
    }
}

void CatalogStore::Tick() {
    for(auto it = tries_.begin(); it != tries_.end();) {
        Job &job = **it;
        if(!job.done.load()) { ++it; continue; }
        Join(job);
        if(!job.cancel.load()) {
            const std::uint32_t id = tried_.id;
            tried_ = std::move(job.tried);
            tried_.id         = id;
            tried_.done       = true;
            tried_.error      = job.error;
            tried_.error_text = std::move(job.error_text);
            tried_.message    = std::move(job.message);
        }
        it = tries_.erase(it);
    }
    std::vector<std::pair<Source, PartRef>> again;  // opened with what was on the card
    for(auto it = jobs_.begin(); it != jobs_.end();) {
        Job &job = **it;
        if(!job.started || !job.done.load()) { ++it; continue; }
        Join(job);
        Part &p = *job.target;
        const bool had = p.state == State::Ready;
        p.refreshing = false;
        if(job.cancel.load()) {}
        else if(job.unchanged) {
            p.stale = Error::None;
            p.stale_text.clear();
            p.time = job.index.time;
        } else if(had && job.error != Error::None && job.error != Error::Login) {
            p.stale      = job.error;
            p.stale_text = std::move(job.error_text);
        } else {
            p.error      = job.error;
            p.error_text = std::move(job.error_text);
            p.message    = std::move(job.message);
            p.folders    = std::move(job.folders);
            p.files      = std::move(job.files);
            p.state      = job.error == Error::None ? State::Ready : State::Error;
            p.stale      = Error::None;
            p.stale_text.clear();
            p.time          = job.index.time;
            p.etag          = std::move(job.index.etag);
            p.last_modified = std::move(job.index.last_modified);
            p.digest        = std::move(job.index.digest);
            Update(job.source, job.target);
            if(job.kept) again.push_back({job.source, job.target});
        }
        // The same index is asked for next: it counts once.
        if(!job.cancel.load() && job.kept) --round_;
        else ++round_done_;
        it = jobs_.erase(it);
    }
    for(const auto &[s, p] : again) {
        const bool rest = jobs_.empty();
        const auto total = round_, done = round_done_;
        const auto &roots = At(s).stack.front()->parts;
        Fetch(s, p, std::find(roots.begin(), roots.end(), p) != roots.end() ? Turn::Normal : Turn::Search);
        if(rest) { round_ = total + 1; round_done_ = done; }
    }
    for(const Source s : kSources) {
        SourceData &d = At(s);
        if(d.scan_more) { d.scan_more = false; Scan(s); }
        // Joining everything is heavy: not for each folder, and less often the more there is.
        if(d.dirty && (d.scanning.empty() || motion::Now() - d.rebuilt > std::max(1.0, d.cost * 30))) {
            d.dirty = false;
            const double start = motion::Now();
            RebuildAll(s);
            d.rebuilt = motion::Now();
            d.cost    = d.rebuilt - start;
            ++d.revision;
        }
    }
    StartJobs();
}

void CatalogStore::ScanFolders() {
    for(const Source s : kSources) At(s).scan = At(s).scan_more = true;
}

CatalogStore::Activity CatalogStore::Now() const {
    Activity a;
    a.done  = round_done_;
    a.total = round_;
    if(jobs_.empty() || round_ == 0) return a;
    double part = 0;
    std::set<std::string> stores;
    const Job *shown = nullptr;
    for(const auto &j : jobs_) {
        if(j->cancel.load()) continue;
        stores.insert(j->catalog);
        if(!shown || (j->started && !shown->started)) shown = j.get();
        const double got = static_cast<double>(j->got.load()), size = static_cast<double>(j->size.load());
        a.bytes += j->got.load();
        if(size > 0) part += std::min(got / size, 1.0) * 0.9;  // then it is read
    }
    a.stores = stores.size();
    a.ratio  = std::min((static_cast<double>(round_done_) + part) / static_cast<double>(round_), 1.0);
    if(shown) {
        a.name    = CatalogName(shown->source, shown->catalog);
        a.opening = shown->target->state == State::Loading;
    }
    return a;
}

std::vector<CatalogStore::Trouble> CatalogStore::Troubles() const {
    std::vector<Trouble> out;
    for(const Source s : kSources) {
        if(At(s).stack.empty()) continue;
        for(const auto &p : At(s).stack.front()->parts)
            if(p->state == State::Error || (p->state == State::Ready && p->stale != Error::None)) out.push_back({s, p.get()});
    }
    return out;
}

std::string CatalogStore::UserOf(Source s, const std::string &catalog) const {
    for(const auto &c : CatalogsOf(*config_, s)) if(c.url == catalog) return c.username;
    return "";
}

std::size_t CatalogStore::ScanLeft() const {
    std::size_t n = 0;
    for(const auto &d : data_) n += d.scanning.size();
    return n;
}

void CatalogStore::Scan(Source s) {
    SourceData &d = At(s);
    if(!d.scan || d.stack.empty()) return;
    auto visit = [&](const Part &p) {
        if(p.state != State::Ready) return;
        const std::string host = HostOf(p.catalog);
        for(const auto &f : p.folders) {
            if(d.scanned.size() >= kMaxScan) return;
            if(d.loaded.count(f->url) || HostOf(f->url) != host || !d.scanned.insert(f->url).second) continue;
            auto part = std::make_shared<Part>();
            part->catalog = f->catalog;
            part->url     = f->url;
            part->headers = f->headers;
            d.scanning.insert(part);
            Fetch(s, part, Turn::Search);
        }
    };
    for(const auto &p : d.stack.front()->parts) visit(*p);
    for(const auto &[url, p] : d.loaded) visit(*p);
}

void CatalogStore::Reorder(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty()) return;
    const auto &list = CatalogsOf(*config_, s);
    const auto place = [&](const PartRef &p) {  // the default server, "", comes first
        if(p->catalog.empty()) return std::ptrdiff_t{-1};
        return std::find_if(list.begin(), list.end(), [&](const auto &c) { return c.url == p->catalog; }) - list.begin();
    };
    for(const auto &l : d.stack) {
        std::stable_sort(l->parts.begin(), l->parts.end(), [&](const PartRef &a, const PartRef &b) { return place(a) < place(b); });
        Combine(*l);
    }
    RebuildAll(s);
    ++d.revision;
}

void CatalogStore::Stop() {
    for(auto *list : {&jobs_, &tries_}) for(auto &job : *list) job->cancel.store(true);
    for(auto *list : {&jobs_, &tries_}) {
        for(auto &job : *list) Join(*job);
        list->clear();
    }
}

void CatalogStore::Combine(Listing &l) {
    std::vector<EntryRef> folders, files;
    l.loading = l.failed = 0;
    l.error   = Error::None;
    l.error_text.clear();
    l.message.clear();
    for(const auto &p : l.parts) {
        if(p->state == State::Loading) { ++l.loading; continue; }
        if(p->state == State::Error) {
            if(l.failed++ == 0) { l.error = p->error; l.error_text = p->error_text; }
            continue;
        }
        if(l.message.empty()) l.message = p->message;
        folders.insert(folders.end(), p->folders.begin(), p->folders.end());
        files.insert(files.end(), p->files.begin(), p->files.end());
    }
    l.folders = MergeFolders(folders);
    l.files   = MergeFiles(files);
    const bool empty = l.folders.empty() && l.files.empty();
    if(l.parts.empty())                             l.state = State::NoSource;
    else if(empty && l.loading > 0)                 l.state = State::Loading;
    else if(empty && l.failed > 0)                  l.state = State::Error;
    else                                            l.state = State::Ready;
}

void CatalogStore::Update(Source s, const PartRef &changed) {
    SourceData &d = At(s);
    if(changed->state == State::Ready) d.scan_more = true;
    if(d.scanning.erase(changed)) {
        if(changed->state == State::Ready) d.loaded.try_emplace(changed->url, changed);
        d.dirty = true;
        return;
    }
    bool shown = false;
    for(std::size_t i = 0; i < d.stack.size(); ++i) {
        Listing &l = *d.stack[i];
        if(std::find(l.parts.begin(), l.parts.end(), changed) == l.parts.end()) continue;
        shown = true;
        if(i > 0 && changed->state == State::Ready) d.loaded[changed->url] = changed;
        Combine(l);
    }
    if(!shown) { d.dirty = true; return; }  // a folder that is not open, only in the search
    RebuildAll(s);
    ++d.revision;
}

void CatalogStore::Reload(Source s) {
    pinx::net::SetLogins(LoginsOf(*config_));

    for(auto &job : jobs_) if(job->source == s) job->cancel.store(true);
    SourceData &d = At(s);
    d.stack.clear();
    d.loaded.clear();
    d.scanned.clear();
    d.scanning.clear();
    d.dirty = false;
    d.all.clear();
    ++d.revision;

    auto root = std::make_shared<Listing>();
    root->url = "/";
    auto add = [&](const std::string &url) {
        auto p = std::make_shared<Part>();
        p->catalog = p->url = url;
        root->parts.push_back(p);
        Fetch(s, p);
    };
    for(const auto &c : CatalogsOf(*config_, s)) if(c.enabled) add(c.url);
    Combine(*root);
    d.stack.push_back(root);
    StartJobs();
}

void CatalogStore::Retry(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty() || d.stack.back()->parts.empty()) { Reload(s); return; }
    Listing &l = *d.stack.back();
    if(l.loading > 0) return;
    const auto bad = [](const PartRef &p) { return p->state == State::Error || p->stale != Error::None; };
    const bool only_failed = std::any_of(l.parts.begin(), l.parts.end(), bad);
    for(const auto &p : l.parts) if(!only_failed || bad(p)) Fetch(s, p);
    Combine(l);
    ++d.revision;
    StartJobs();
}

void CatalogStore::RetryFailed(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty()) return;
    Listing &root = *d.stack.front();
    for(const auto &p : root.parts) if(p->state == State::Error || p->stale != Error::None) Fetch(s, p);
    Combine(root);
    ++d.revision;
    StartJobs();
}

void CatalogStore::Open(Source s, const EntryRef &folder) {
    SourceData &d = At(s);
    auto l  = std::make_shared<Listing>();
    l->url  = folder->url;
    l->name = folder->name;
    auto add = [&](const Entry &e) {
        if(const auto it = d.loaded.find(e.url); it != d.loaded.end() && it->second->state == State::Ready) {
            l->parts.push_back(it->second);
            return;
        }
        auto p = std::make_shared<Part>();
        p->catalog = e.catalog;
        p->url     = e.url;
        p->headers = e.headers;
        l->parts.push_back(p);
        Fetch(s, p, Turn::First);
    };
    if(folder->options.empty()) add(*folder);
    else for(const auto &o : folder->options) add(*o);
    Combine(*l);
    d.stack.push_back(l);
    ++d.revision;
    StartJobs();
}

bool CatalogStore::Up(Source s) {
    SourceData &d = At(s);
    if(d.stack.size() < 2) return false;
    const auto &parts = d.stack.back()->parts;
    // One that is only being brought up to date goes on: the search uses it too.
    for(auto &job : jobs_)
        if(job->target->state == State::Loading && std::find(parts.begin(), parts.end(), job->target) != parts.end()) job->cancel.store(true);
    d.stack.pop_back();
    ++d.revision;
    return true;
}

const CatalogStore::Listing &CatalogStore::Current(Source s) const {
    static const Listing kEmpty;
    const SourceData &d = At(s);
    return d.stack.empty() ? kEmpty : *d.stack.back();
}

std::string CatalogStore::Path(Source s) const {
    std::string out;
    const auto &stack = At(s).stack;
    for(std::size_t i = 1; i < stack.size(); ++i) out += " / " + stack[i]->name;
    return out;
}

const CatalogStore::Part *CatalogStore::Root(Source s, const std::string &catalog) const {
    const SourceData &d = At(s);
    if(!d.stack.empty())
        for(const auto &p : d.stack.front()->parts) if(p->catalog == catalog) return p.get();
    return nullptr;
}

std::string CatalogStore::CatalogName(Source s, const std::string &catalog) const {
    std::unordered_map<std::string, int> used;
    for(const auto &c : CatalogsOf(*config_, s)) {
        const std::string name = c.name.empty() ? HostOf(c.url) : c.name;
        const int n = ++used[name];
        if(c.url == catalog) return n == 1 ? name : name + " (" + std::to_string(n) + ")";
    }
    return HostOf(catalog);  // removed since
}

EntryRef CatalogStore::Latest(const EntryRef &e) const {
    for(const auto &o : At(e->source).all) if(SameItem(*o, *e)) return o;
    return e;
}

void CatalogStore::RebuildAll(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty()) { d.all.clear(); return; }
    const Listing &root = *d.stack.front();
    if(d.loaded.empty()) { d.all = root.files; return; }
    // By catalog, so the options follow the order in Settings.
    std::vector<EntryRef> raw;
    for(const auto &p : root.parts) {
        if(p->state == State::Ready) raw.insert(raw.end(), p->files.begin(), p->files.end());
        for(const auto &[url, l] : d.loaded)
            if(l->catalog == p->catalog && l->state == State::Ready) raw.insert(raw.end(), l->files.begin(), l->files.end());
    }
    d.all = MergeFiles(raw);
}

void CatalogStore::EachFile(Source s, const std::function<void(const EntryRef &)> &use) const {
    const SourceData &d = At(s);
    if(d.stack.empty()) return;
    const auto all = [&](const Part &p) { if(p.state == State::Ready) for(const auto &e : p.files) use(e); };
    for(const auto &p : d.stack.front()->parts) all(*p);
    for(const auto &[url, p] : d.loaded) all(*p);
}

bool CatalogStore::HasUnopenedFolders() const {
    for(const auto &d : data_) {
        auto unopened = [&](const Part &p) {
            return std::any_of(p.folders.begin(), p.folders.end(), [&](const EntryRef &f) { return !d.loaded.count(f->url); });
        };
        if(!d.stack.empty())
            for(const auto &p : d.stack.front()->parts) if(unopened(*p)) return true;
        for(const auto &[url, p] : d.loaded) if(unopened(*p)) return true;
    }
    return false;
}

}
