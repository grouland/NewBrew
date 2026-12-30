#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <app/Config.hpp>
#include <download/DownloadManager.hpp>
#include <install/ArchiveInstaller.hpp>
#include <install/InstallManager.hpp>
#include <ui/CatalogStore.hpp>

namespace pinx::ui {

struct Transfer {
    enum class State { Waiting, Active, Done, Failed, Canceled };
    // Steps while active. A package streamed into the console has only the first.
    enum class Stage { Transferring, Verifying, WaitingInstall, Unpacking, Installing, Cleaning };
    // What the item goes through, as shown under its bar. Stream is a package
    // that is downloaded, unpacked and installed at the same time.
    enum class Step { Stream, Download, Extract, Install, Clean };

    EntryRef      entry;
    State         state   = State::Waiting;
    Stage         stage   = Stage::Transferring;
    bool          install = true;    // false: plain download, always to the SD card
    bool          to_nand = false;   // target chosen when the item was queued
    bool          live = false;      // unpacked while it arrives, without being saved
    bool          no_live = false;   // that was tried, and the file has to be saved
    bool          processed = false; // downloaded, and what it had is in place
    std::string   where;             // folder of the homebrew that was unpacked
    bool          cancel_requested = false, delete_on_cancel = false;
    bool          remove_after = true;  // the downloaded file goes away in the end
    std::uint64_t done = 0, total = 0;  // of the current stage
    std::uint32_t part = 0, parts = 1;  // package of an archive, from 0
    std::string   error, warning;    // detail from the managers, in English
    pinx::app::Problem problem = pinx::app::Problem::None;  // why it failed
    bool          kept = false;      // it failed, and part of it is already here
    std::vector<pinx::install::InstallNotice> notices;      // what the user should know, also while it runs

    // Measured while active, in bytes per second. Negative: not known yet.
    double speed = 0, peak = 0, average = 0;
    double seconds_left = -1;
    bool   stalled = false;          // no bytes for 10 s

    bool   Installed() const { return install || processed; }
    bool   Moving() const { return stage != Stage::Verifying && stage != Stage::WaitingInstall; }
    // Trying again goes on from what is already in the console or on the card.
    bool   GoesOn() const { return state == State::Failed && kept; }
    bool   Pending() const { return state == State::Waiting || state == State::Active; }
    // Of the files of one item, the highest is the one to show.
    int    Rank() const { return Pending() ? 3 : state == State::Done ? 2 : state == State::Failed ? 1 : 0; }
    double Ratio() const { return total ? static_cast<double>(done) / static_cast<double>(total) : 0; }
    std::vector<Step> Steps() const;
    Step   Current() const;
    double Overall() const;          // 0..1 over every step; never goes back
    int    Percent() const { return static_cast<int>(Overall() * 100); }
};
using TransferRef = std::shared_ptr<Transfer>;

// A file in the downloads folder, from this or another session.
struct SavedFile {
    std::string   name;
    bool          partial = false;
    std::uint64_t size = 0;
};

// The waiting line lives here, not in the managers: they receive one item at a
// time. InstallManager clears the error of a failed job as soon as it starts
// the next one, and DownloadManager refuses a second download; handing over a
// single item avoids both and lets the user remove a waiting one.
//
// Archives and homebrew are unpacked and installed after the download, never
// together with a package: both write to the same places of the console.
class TransferQueue {
    public:
        TransferQueue(const pinx::app::Config *config, pinx::install::InstallManager *installer,
                      pinx::download::DownloadManager *downloader)
            : config_(config), installer_(installer), downloader_(downloader) {}

        void Tick();                       // every frame, on any screen

        bool Add(const EntryRef &entry);   // false: the same URL is pending, or it cannot be saved
        // Stops an active item or removes a waiting one. The downloaded part is
        // kept to continue later, unless |delete_file|.
        void Cancel(const TransferRef &t, bool delete_file = false);
        void CancelAll();
        void Remove(const TransferRef &t);  // one that ended leaves the lists, with what it left halfway
        bool Retry(const TransferRef &t);
        // One that waits changes places with the one before (-1) or after (1) it, or goes
        // ahead of all. An installation and a download still run side by side.
        void Move(const TransferRef &t, int by);
        void PutFirst(const TransferRef &t);
        // What was pending when the app closed goes back to the line, and a package that
        // failed, to the failures; returns how many are in the line.
        std::size_t Restore();
        void Keep();  // on the way out, before CancelAll()
        void Stop() { archives_.shutdown(); }  // before the services are closed

        // Files on the card, except the ones in use.
        std::vector<SavedFile> SavedFiles() const;
        bool DeleteFile(const std::string &name);  // complete and partial

        // No installation starts while held: a title is being removed.
        void SetHold(bool on) { hold_ = on; }
        bool Installing(std::uint64_t title_id) const;  // it, or something unknown
        // Files are being written to sdmc:/switch, or maybe.
        bool Unpacking() const { return lanes_[1].item && lanes_[1].item->stage >= Transfer::Stage::Unpacking; }
        // Something is being installed in the console, or maybe.
        bool Installing() const { return lanes_[0].item || Unpacking(); }
        void Forget(std::uint64_t title_id);            // it is no longer installed
        void ForgetHomebrew(const std::string &path);   // the same for an .nro
        // What was installed since the last call.
        std::vector<TransferRef> TakeInstalled() { return std::exchange(installed_, {}); }
        // What the user should be told now, on any screen: items that failed, or that got a new notice.
        std::vector<TransferRef> TakeNews() { return std::exchange(news_, {}); }

        TransferRef Find(const std::string &url) const;  // latest state of that item
        // Of any of its options: the one pending, else the best outcome.
        TransferRef Find(const Entry &item) const;
        std::vector<TransferRef> With(std::initializer_list<Transfer::State> states) const;
        std::vector<TransferRef> Active() const;  // the installation always comes first
        std::vector<TransferRef> Waiting() const { return With({Transfer::State::Waiting}); }
        std::size_t PendingCount() const;

    private:
        struct Sample { double t; std::uint64_t bytes; };
        struct Lane {
            TransferRef        item;
            std::deque<Sample> samples;
            double             started = 0, last_byte = 0, next_sample = 0;
            std::uint64_t      first_bytes = 0;
        };

        const pinx::app::Config         *config_;
        pinx::install::InstallManager   *installer_;
        pinx::download::DownloadManager *downloader_;
        pinx::install::ArchiveInstaller  archives_;
        std::vector<TransferRef>         items_;    // oldest first
        std::vector<TransferRef>         installed_, news_;  // not taken yet
        bool                             hold_ = false;
        bool                             tidy_ = false;  // there may be leftovers of who is gone
        std::string                      kept_;     // addresses in the file, in order
        double                           opened_ = 0;
        bool                             leaving_ = false;
        std::array<Lane, 2>              lanes_;    // 0 = install, 1 = download

        std::string PendingUrls() const;
        void Write(bool only_failed = false) const;
        void Tell(const TransferRef &t) { if(std::find(news_.begin(), news_.end(), t) == news_.end()) news_.push_back(t); }
        void SetNotices(const TransferRef &t, const std::vector<pinx::install::InstallNotice> &notices);
        bool Tidy();
        void PollInstall(Lane &lane);
        void PollDownload(Lane &lane);
        void PollArchive(Lane &lane);
        void PollLive(Lane &lane);
        void SetStage(Lane &lane, Transfer::Stage stage);
        void StartNext(Lane &lane, bool install);
        void Measure(Lane &lane);
        void Finish(Lane &lane, Transfer::State state);
};

}
