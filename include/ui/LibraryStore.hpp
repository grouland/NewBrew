#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <switch.h>

#include <ui/CatalogStore.hpp>

namespace pinx::ui {

// A game installed on the console, with the room it takes together with its
// updates and DLC. The icon is asked from CoverStore, through |entry->icon_url|.
struct Title {
    EntryRef      entry;
    std::uint64_t sd = 0, nand = 0;
};

// The games installed on the console. Reading and removing run on a thread;
// everything here is called from the UI thread only.
class LibraryStore {
    public:
        enum class State { Loading, Ready, Error };

        ~LibraryStore() { Stop(); }

        void Tick();    // every frame, on any screen
        void Reload();  // what is shown stays until the new list is ready
        void Remove(const EntryRef &title);  // game, updates and DLC; saves stay
        void Stop();    // before the services are closed

        State  GetState() const { return state_; }
        Result Error() const { return error_; }
        const std::vector<Title> &Titles() const { return titles_; }
        std::uint32_t Revision() const { return revision_; }  // changes with the list
        const EntryRef &Removing() const { return removing_; }

        // The end of a removal, delivered once.
        struct Outcome { EntryRef title; Result rc = 0; };
        bool TakeOutcome(Outcome &out);

        // NewBrew may be running in the place of a game, which cannot be removed.
        static bool IsRunning(const Entry &title);
        // Asks the console to start the game. When it accepts, the app has to close.
        static Result Launch(const Entry &title);

    private:
        State              state_ = State::Loading;
        Result             error_ = 0;
        std::vector<Title> titles_;
        std::uint32_t      revision_ = 0;
        EntryRef           removing_;
        Outcome            outcome_;
        bool               again_ = false;  // asked while the thread was busy

        std::thread        worker_;
        std::atomic<bool>  busy_{false}, stop_{false};
        // Written by the thread, read after |busy_| goes off.
        std::vector<Title> read_;
        Result             read_rc_ = 0, remove_rc_ = 0;

        void Start(const EntryRef &remove);
        void Read();
};

}
