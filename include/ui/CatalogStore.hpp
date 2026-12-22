#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <switch.h>

#include <app/Config.hpp>

namespace pinx::ui {

enum class Source : u8 { Games = 0, Ports, Count };

struct Entry {
    std::string name, url, icon_url, filename, format, version, sha256;
    std::string description, notes, publisher, region, genre, ported_from;
    std::uint64_t size = 0, title_id = 0, release_date = 0;
    bool   size_authoritative = false;
    bool   is_installable     = false;
    bool   is_directory       = false;
    Source source             = Source::Ports;

    std::vector<std::string> genres;  // |genre| split at commas
    std::string key;                  // folded name: sorting and search
    std::string hay;                  // folded publisher, genre and origin
};
using EntryRef = std::shared_ptr<const Entry>;

// Lower case without Latin accents, so "Ação" matches "acao".
std::string Fold(const std::string &s);

// Loads and keeps the catalog of each tab: one index per source, plus the
// folders the user has opened. Network and parsing run on worker threads;
// everything else is called from the UI thread only.
class CatalogStore {
    public:
        enum class State { NoSource, Loading, Ready, Error };
        enum class Error { None, Network, Invalid, Locked, Thread };

        struct Listing {
            std::string url, name;
            State       state = State::Loading;
            Error       error = Error::None;
            std::string error_text;  // detail from the network or the parser, in English
            std::string message;     // text sent by the server
            std::vector<EntryRef> folders, files;
        };

        explicit CatalogStore(const pinx::app::Config *config);
        ~CatalogStore();

        void Tick();
        void Stop();  // cancels and joins; call before the sockets close

        void Reload(Source s);  // forgets everything and loads the root index
        void Retry(Source s);   // loads the current folder again
        void Open(Source s, const EntryRef &folder);
        bool Up(Source s);      // false when already at the root

        const Listing &Current(Source s) const;
        std::string Path(Source s) const;  // names of the open folders, " / " separated
        // Bumped whenever something a screen shows for |s| changes.
        std::uint32_t Revision(Source s) const { return At(s).revision; }

        // Files of every folder loaded so far, without repeated URLs.
        const std::vector<EntryRef> &AllFiles(Source s) const { return At(s).all; }
        bool HasUnopenedFolders() const;

    private:
        struct Job;
        struct SourceData {
            std::vector<std::shared_ptr<Listing>>           stack;    // root first
            std::map<std::string, std::shared_ptr<Listing>> loaded;   // by URL
            std::vector<EntryRef>                           all;
            std::uint32_t                                   revision = 1;
        };

        const pinx::app::Config *config_;
        std::array<SourceData, static_cast<std::size_t>(Source::Count)> data_;
        std::vector<std::unique_ptr<Job>> jobs_;

        SourceData       &At(Source s)       { return data_[static_cast<std::size_t>(s)]; }
        const SourceData &At(Source s) const { return data_[static_cast<std::size_t>(s)]; }
        void Fetch(Source s, const std::shared_ptr<Listing> &target);
        void RebuildAll(Source s);
        static void Worker(void *arg);
};

}
