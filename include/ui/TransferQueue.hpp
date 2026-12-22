#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include <app/Config.hpp>
#include <download/DownloadManager.hpp>
#include <install/InstallManager.hpp>
#include <ui/CatalogStore.hpp>

namespace pinx::ui {

struct Transfer {
    enum class State { Waiting, Active, Done, Failed, Canceled };

    EntryRef      entry;
    State         state   = State::Waiting;
    bool          install = true;    // false: plain download, always to the SD card
    bool          to_nand = false;   // target chosen when the item was queued
    bool          verifying = false;
    bool          cancel_requested = false;
    std::uint64_t done = 0, total = 0;
    std::string   error, warning;    // detail from the managers, in English

    // Measured while active, in bytes per second. Negative: not known yet.
    double speed = 0, peak = 0, average = 0;
    double seconds_left = -1;
    bool   stalled = false;          // no bytes for 10 s

    bool   Pending() const { return state == State::Waiting || state == State::Active; }
    double Ratio() const { return total ? static_cast<double>(done) / static_cast<double>(total) : 0; }
    int    Percent() const { return static_cast<int>(Ratio() * 100); }
};
using TransferRef = std::shared_ptr<Transfer>;

// The waiting line lives here, not in the managers: they receive one item at a
// time. InstallManager clears the error of a failed job as soon as it starts
// the next one, and DownloadManager refuses a second download; handing over a
// single item avoids both and lets the user remove a waiting one.
class TransferQueue {
    public:
        TransferQueue(const pinx::app::Config *config, pinx::install::InstallManager *installer,
                      pinx::download::DownloadManager *downloader)
            : config_(config), installer_(installer), downloader_(downloader) {}

        void Tick();                       // every frame, on any screen

        void Add(const EntryRef &entry);   // ignored while the same URL is pending
        void Cancel(const TransferRef &t); // stops an active item or removes a waiting one;
                                           // no effect while verifying, which cannot stop
        void CancelAll();

        TransferRef Find(const std::string &url) const;  // latest state of that item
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
        std::vector<TransferRef>         items_;    // oldest first
        std::array<Lane, 2>              lanes_;    // 0 = install, 1 = download

        void Poll(Lane &lane, bool install);
        void StartNext(Lane &lane, bool install);
        void Measure(Lane &lane);
        void Finish(Lane &lane, Transfer::State state);
};

}
