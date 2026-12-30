#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <switch.h>

#include <ui/CatalogStore.hpp>

namespace pinx::ui {

// A title installed on the console, with the room it takes together with its updates
// and DLC; or a homebrew, an .nro in sdmc:/switch, whose path is |entry->url|. The icon
// is asked from CoverStore, through |entry->icon_url|.
struct Title {
    EntryRef      entry;
    std::uint64_t sd = 0, nand = 0;
    std::uint64_t when = 0;   // grows with time, to put them in order; a date only for homebrew
    std::string   folder;     // of a homebrew that is the only one in it, so it can go too
    // Of a title, as the console keeps it: the highest of the game and its update.
    std::optional<std::uint32_t> number;
};
inline bool IsHomebrew(const Entry &e) { return !e.url.empty(); }
inline bool SameTitle(const Entry &a, const Entry &b) { return a.title_id == b.title_id && a.url == b.url; }

class LibraryStore;

// The tab each installed title belongs to. The console does not tell a game from a port.
class TitleKinds {
    public:
        void   Clear() { known_.clear(); }
        void   Add(Source s, const std::vector<EntryRef> &items);  // of the catalogs of that tab
        Source Of(LibraryStore &library, const Entry &title) const;

    private:
        std::unordered_map<std::uint64_t, Source> known_;
};

// What is installed on the console and on the card. Reading and removing run on a
// thread; everything here is called from the UI thread only.
class LibraryStore {
    public:
        enum class State { Loading, Ready, Error };

        ~LibraryStore() { Stop(); }

        void Tick();    // every frame, on any screen
        void Reload();  // what is shown stays until the new list is ready
        // Game, updates and DLC; saves stay. Of a homebrew, the .nro or its |folder|,
        // and its shortcuts in the HOME menu.
        void Remove(const EntryRef &title, const std::string &folder = "");
        // Puts a homebrew in the HOME menu.
        void MakeShortcut(const EntryRef &nro, bool nand);
        void Stop();    // before the services are closed

        State  GetState() const { return state_; }
        Result Error() const { return error_; }  // of the titles; the homebrew may be there
        const std::vector<Title> &Titles() const { return titles_; }
        std::uint32_t Revision() const { return revision_; }  // changes with the list
        const EntryRef &Removing() const { return removing_; }
        bool Writing() const { return removing_ || linking_; }  // in the console: nothing may be installed now

        // From which tab something was installed, and when. Written by this app since 1.5.9.
        // And what it was, if it was kept: the version of a store may not be the one the app
        // says it has.
        struct Origin { Source source; std::uint64_t when = 0; std::string url, catalog, name, version; };
        const Origin *OriginOf(const Entry &title);
        // The same for each title, in the files of the app.
        static std::string KeyOf(const Entry &title);
        void Remember(const Entry &item, const std::string &where);  // |where|: see Transfer

        // The end of a removal, delivered once.
        struct Outcome {
            EntryRef title;
            Result   rc = 0;
            bool     folder_left = false;  // the app is gone; |rc| is about its folder
            // Of a homebrew, its shortcuts in the HOME menu: the ones erased, and why another was not.
            std::vector<std::uint64_t> shortcuts;
            Result   shortcut_rc = 0;
            bool     shortcut_running = false;  // this app was opened from it
        };
        // Nothing was erased: there is another app in the folder, or it is not to be touched.
        static constexpr Result kRefused = MAKERESULT(Module_Libnx, LibnxError_BadInput);
        bool TakeOutcome(Outcome &out);

        // The same for a shortcut. It may have been there already, made by any app.
        enum class Made { New, There, Failed };
        struct Shortcut { EntryRef title; Made made = Made::New; std::string error; };
        bool TakeShortcut(Shortcut &out);

        // NewBrew may be running in the place of a game, which cannot be removed.
        static bool IsRunning(const Entry &title);
        // Asks the console to start it, or hbloader when it is a homebrew. When it accepts, the app has to close.
        static Result Launch(const Entry &title);

    private:
        State              state_ = State::Loading;
        Result             error_ = 0;
        std::vector<Title> titles_;
        std::uint32_t      revision_ = 0;
        EntryRef           removing_;
        Outcome            outcome_;
        std::map<std::string, Origin> origins_;  // by title ID or folder
        bool               origins_read_ = false;
        bool               again_ = false;  // asked while the thread was busy

        std::thread        worker_;
        std::atomic<bool>  busy_{false}, stop_{false};
        // Written by the thread, read after |busy_| goes off.
        std::vector<Title> read_;
        Result             read_rc_ = 0, remove_rc_ = 0;
        bool               folder_left_ = false;
        std::vector<std::uint64_t> shortcuts_;
        Result             shortcut_rc_ = 0;
        bool               shortcut_running_ = false;
        EntryRef           linking_;
        bool               link_to_nand_ = false;
        Shortcut           linked_;   // written by the thread until it ends

        void Start(const EntryRef &remove, const std::string &folder = "");
        void RemoveShortcuts(const std::string &nro);
        void Read();
        void ReadTitles();
        void ReadHomebrew();
        void LoadOrigins();
        void SaveOrigins() const;
};

}
