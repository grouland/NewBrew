#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <ui/CatalogStore.hpp>
#include <ui/LibraryStore.hpp>
#include <ui/TransferQueue.hpp>

namespace pinx::ui {

// What is installed as the stores see it: which of their items are already here, and which
// have a newer version. It asks nothing from the network: the catalogs are already loaded.
// Called from the UI thread only.
class UpdateStore {
    public:
        struct Update {
            EntryRef    title;       // what is installed
            EntryRef    item;        // what brings the new version, ready for the queue
            std::string from, to;    // versions, as they are shown
            std::string key;         // see LibraryStore::KeyOf
            std::string version;     // the new one, as it is kept when the user ignores it
        };
        enum class Here { No, Installed, Outdated };

        UpdateStore(pinx::app::Config *config, CatalogStore *catalog, LibraryStore *library, TransferQueue *queue)
            : config_(config), catalog_(catalog), library_(library), queue_(queue) {}

        void Tick();  // every frame, on any screen

        // The ones there are, by name: without what the user ignores or has just updated.
        const std::vector<Update> &All() const { return all_; }
        std::uint32_t Revision() const { return revision_; }  // changes with them

        // Not in the queue yet: what "update all" would add; and the ones on their way.
        std::size_t Left() const;
        std::size_t Running() const { return all_.size() - Left(); }
        std::uint64_t LeftBytes() const;
        std::size_t Start(const Update &u) { return Add(u) ? 1 : 0; }
        std::size_t StartAll();  // how many went to the queue
        bool Ignore(const std::string &key, const std::string &version);  // false: it could not be saved
        std::size_t Ignored() const { return ignored_; }  // there is an update, but the user does not want it
        bool ForgetIgnored();

        // Of an item of a catalog; a game is as updated as the best its stores have.
        Here Of(const Entry &item) const;
        const Update *For(const Entry &item) const;     // of an item, or of what is installed
        const Title  *Installed(const Entry &item) const;

    private:
        pinx::app::Config *config_;
        CatalogStore      *catalog_;
        LibraryStore      *library_;
        TransferQueue     *queue_;

        std::vector<Title>   titles_;
        std::vector<Update>  found_, all_;
        std::unordered_map<std::string, std::size_t> here_;   // address in a store -> |titles_|
        std::unordered_map<std::string, std::size_t> by_key_; // title -> |all_|
        std::array<std::uint32_t, kSourceCount> catalogs_{};
        std::uint32_t library_at_ = 0, revision_ = 1;
        std::size_t   ignored_ = 0;
        bool          scanned_ = false;

        void Rebuild();
        void Filter();
        bool Add(const Update &u);
};

}
