#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <switch.h>

#include <app/Config.hpp>
#include <catalog/IndexParser.hpp>

namespace pinx::ui {

enum class Source : u8 { Games = 0, Ports, Homebrew, Count };
constexpr s32 kSourceCount = static_cast<s32>(Source::Count);
constexpr std::array<Source, kSourceCount> kSources = {Source::Games, Source::Ports, Source::Homebrew};

// As written in the files of the app.
constexpr const char *SourceKey(Source s) { return s == Source::Games ? "games" : s == Source::Ports ? "ports" : "homebrew"; }
std::optional<Source> ParseSource(const std::string &key);

// The catalogs of a tab, in the settings.
template <class C>
auto &CatalogsOf(C &config, Source s) { return s == Source::Games ? config.games : s == Source::Ports ? config.ports : config.homebrew; }

struct Entry;
using EntryRef = std::shared_ptr<const Entry>;

// The game a package is of. An update adds 0x800 to its ID; those of the eShop share the
// upper part of it with their DLC, but the ID of a port may end in anything.
constexpr std::uint64_t GameOf(std::uint64_t id) {
    if((id & 0xFFF) == 0x800) return id - 0x800;
    return id >> 56 == 1 ? id & ~0x1FFFULL : id;
}
constexpr bool IsDlc(std::uint64_t id) { return (id & 0xFFF) != 0x800 && id != GameOf(id); }

using HeaderList = std::shared_ptr<const std::vector<std::string>>;

// A new field also goes to EntryPack.cpp, and changes its format.
struct Entry {
    std::string name, url, icon_url, filename, format, version, sha256;
    std::string storage_title;        // original name when the display title was cleaned
    std::string alternate_icon_url;   // verified optional GameTDB cover
    std::string description, notes, changes, publisher, region, genre, ported_from;
    std::uint64_t size = 0, title_id = 0, release_date = 0;
    std::uint8_t score = 0;           // of the critics, 1 to 100; 0 = not reviewed
    std::string  score_platform;      // of the version reviewed; "" = the one of the Switch
    bool   size_authoritative = false;
    bool   is_installable     = false;
    bool   is_directory       = false;
    bool   name_from_filename = false;
    bool   icon_is_fallback   = false;
    bool   genre_is_fallback  = false;
    Source source             = Source::Ports;

    std::vector<std::string> genres;  // |genre| split at commas
    std::string key;                  // folded name: sorting and search
    std::string hay;                  // folded publisher, genre and origin

    std::string   catalog;            // address of the catalog it came from
    HeaderList    headers;            // what the store wants in its requests; may be null
    std::uint64_t match_id = 0;       // title ID, also when only the file name has it
    std::string   match_name;         // folded name without the extension
    std::string   binary;             // folded path of its .nro, from the root of the card; "" = not known

    // To put the editions of a game together. Worked out on the thread that reads the
    // catalog: joining thousands of items happens between two frames.
    std::string      family, family_publisher;
    unsigned         family_edition = 0;
    std::string_view family_region;   // of a constant; "" = not known

    // Individual packages for this item; game families only put base games here.
    std::vector<EntryRef> options;
    // Related items, each with its own package options.
    std::vector<EntryRef> dlcs, updates;
};

// The two entries share an address: the same item before and after a merge.
bool SameItem(const Entry &a, const Entry &b);
// |item| pointing to the file of |option|, one of its options.
EntryRef WithOption(const Entry &item, const Entry &option);

using pinx::catalog::Unescape;

// Of a base game. Reads a bundled table: call from a worker.
void FillScore(Entry &e, std::uint64_t base_id);

// Lower case without Latin accents, so "Ação" matches "acao".
std::string Fold(const std::string &s);

// Loads and keeps the catalogs of each tab: the index of every configured
// address, plus the folders the user has opened, joined so that a repeated item
// shows once. Network and parsing run on worker threads;
// everything else is called from the UI thread only.
class CatalogStore {
    public:
        enum class State { NoSource, Loading, Ready, Error };
        enum class Error { None, Network, Invalid, Locked, Thread, Login, Forbidden, Page, NoHost, Server };

        // One index, as a catalog sent it.
        struct Part {
            std::string catalog, url;
            HeaderList  headers;
            State       state = State::Loading;
            Error       error = Error::None;
            std::string error_text;  // detail from the network or the parser, in English
            std::string message;     // text sent by the server
            std::vector<EntryRef> folders, files;

            // It opens with what the store sent the last time, kept on the card, and asks
            // for it again meanwhile. What is here stays if that fails.
            bool          refreshing = false;
            Error         stale = Error::None;  // why it could not be brought up to date
            std::string   stale_text;
            std::uint64_t time = 0;             // when the store sent this, in seconds
            std::string   etag, last_modified, digest;  // of the index here
        };
        using PartRef = std::shared_ptr<Part>;

        // What a tab shows: the root or a folder, joining the parts of each
        // catalog. Ready as soon as one part has items; |error| is the first one.
        struct Listing {
            std::string url, name;
            State       state = State::Loading;
            Error       error = Error::None;
            std::string error_text, message;
            std::vector<EntryRef> folders, files;
            std::vector<PartRef>  parts;
            std::size_t loading = 0, failed = 0;  // how many parts
        };

        explicit CatalogStore(const pinx::app::Config *config);
        ~CatalogStore();

        void Tick();
        void Stop();  // cancels and joins; call before the sockets close

        void Reload(Source s);  // forgets everything and loads the root indexes
        void Retry(Source s);   // loads the current folder again, or only what failed in it
        void RetryFailed(Source s);  // the root indexes that failed
        void Open(Source s, const EntryRef &folder);
        bool Up(Source s);      // false when already at the root

        const Listing &Current(Source s) const;
        std::string Path(Source s) const;  // names of the open folders, " / " separated
        // Bumped whenever something a screen shows for |s| changes.
        std::uint32_t Revision(Source s) const { return At(s).revision; }

        // Root index of one catalog; nullptr when it is not in use.
        const Part *Root(Source s, const std::string &catalog) const;
        // Name chosen by the user or the host of the address; repeated ones are numbered.
        std::string CatalogName(Source s, const std::string &catalog) const;
        // The item as it is now, with the options found since |e| was taken.
        EntryRef Latest(const EntryRef &e) const;

        // Files of every folder loaded so far, without repeated items.
        const std::vector<EntryRef> &AllFiles(Source s) const { return At(s).all; }
        bool HasUnopenedFolders() const;
        // Every file loaded so far as its store lists it: also the updates of a game that
        // no store has, which a tab leaves out.
        void EachFile(Source s, const std::function<void(const EntryRef &)> &use) const;

        // Loads the folders nobody opened, and the ones inside them, for the search.
        // Only on the server of their catalog: a link to another one is up to the user.
        void ScanFolders();
        std::size_t ScanLeft() const;  // still loading or waiting

        // What is being asked of the stores right now, for the bar in the footer.
        struct Activity {
            std::size_t   done = 0, total = 0;  // indexes, since everything was last at rest
            double        ratio = 0;            // counting also what has come of each one
            std::uint64_t bytes = 0;            // of the ones on the way
            std::string   name;                 // one of the stores
            bool          opening = false;      // it has nothing to show yet
            std::size_t   stores = 0;           // how many different ones
        };
        Activity Now() const;
        bool     Busy() const { return !jobs_.empty(); }
        // The indexes in use that failed or are not up to date.
        struct Trouble { Source source; const Part *part; };
        std::vector<Trouble> Troubles() const;

        // Follows the order of the settings, without the network.
        void Reorder(Source s);

        // Asks for the index of a store that is not in the settings yet, only to say what it has:
        // nothing is kept, on the card or here. One at a time: the last one asked for.
        struct Tried {
            std::uint32_t id = 0;
            bool          done = false;
            Error         error = Error::None;
            std::string   error_text, message;
            std::size_t   files = 0, folders = 0;
            std::vector<std::string> names;  // of the first ones
            std::uint64_t got = 0;           // bytes so far
        };
        // |with|: the settings as they would be with it, for the logins. 0: it cannot be tried now.
        std::uint32_t Try(Source s, const pinx::app::CatalogSource &store, const pinx::app::Config &with);
        Tried LastTry() const;

    private:
        struct Job;
        struct SourceData {
            std::vector<std::shared_ptr<Listing>> stack;    // root first
            std::map<std::string, PartRef>        loaded;   // folders, by URL
            std::vector<EntryRef>                 all;
            std::uint32_t                         revision = 1;

            bool                  scan = false, scan_more = false;  // asked for; there may be new folders
            std::set<std::string> scanned;    // addresses already tried
            std::set<PartRef>     scanning;
            bool                  dirty = false;  // folders came in since the last RebuildAll
            double                rebuilt = 0, cost = 0;  // when, and how long it took
        };

        const pinx::app::Config *config_;
        std::array<SourceData, static_cast<std::size_t>(Source::Count)> data_;
        std::vector<std::unique_ptr<Job>> jobs_;
        std::vector<std::unique_ptr<Job>> tries_;  // the last one, and canceled ones on their way out
        Tried                             tried_;

        SourceData       &At(Source s)       { return data_[static_cast<std::size_t>(s)]; }
        const SourceData &At(Source s) const { return data_[static_cast<std::size_t>(s)]; }
        // Waits for its turn. The search opens folders by itself, after all the rest;
        // what the user is looking at goes before everything.
        enum class Turn { Search, Normal, First };
        std::size_t round_ = 0, round_done_ = 0;  // see Activity
        void Fetch(Source s, const PartRef &target, Turn turn = Turn::Normal);
        std::string UserOf(Source s, const std::string &catalog) const;
        void StartJobs();
        void Scan(Source s);
        void Update(Source s, const PartRef &changed);
        static void Combine(Listing &l);
        void RebuildAll(Source s);
        static void Worker(void *arg);
        static bool Start(Job &job, int core);
        static void Join(Job &job);
};

}
