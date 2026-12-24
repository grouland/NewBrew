#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace pinx::app {

// Looks for a newer NewBrew in the releases of its repository, downloads it and
// puts it in place of the running one. The network runs on a thread; the file is
// only replaced by Finish(), after the window and its romfs are closed.
class Updater {
    public:
        enum class State { Idle, Checking, Latest, Available, Downloading, Ready, Failed };
        enum class Problem { None, Network, Certificate, Answer, Space, Damaged, File };

        struct Snapshot {
            State         state   = State::Idle;
            Problem       problem = Problem::None;
            std::string   detail;            // in English, from the network
            std::string   version, notes;    // of the release found
            std::uint64_t size = 0, done = 0;
        };

        ~Updater() { Stop(); }

        void Check();
        void Download();  // the release found by Check()
        void Cancel() { cancel_.store(true); }
        void Stop();      // cancels and joins; call before the sockets close
        Snapshot Get() const;

        // Where this app is on the card. |argv0| is not a file there in an emulator
        // or when sent by nxlink: the new version then goes to the usual folder.
        static void SetSelf(const char *argv0);
        static bool KnowsSelf();
        static std::string Target();

        static void Accept();  // the downloaded version replaces this one on the way out
        static void Finish();  // the last thing main() does
        // What the last Finish() did: "" = nothing to tell, "ok", "elsewhere" (this is
        // still the old one) or "failed". Clears what a canceled update left behind.
        static std::string TakeResult();

    private:
        void Start(void (Updater::*job)());
        void RunCheck();
        void RunDownload();
        void Fail(Problem p, const std::string &detail = "");
        void Set(State s);

        std::thread        worker_;
        std::atomic<bool>  cancel_{false};
        mutable std::mutex mtx_;  // guards the two below
        Snapshot           now_;
        std::string        url_, sha256_;
};

// 1, 0 or -1 as |a| is newer than, the same as or older than |b| ("1.10.0" > "1.9").
int CompareVersions(const std::string &a, const std::string &b);

}
