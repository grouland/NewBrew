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

        // |beta|: pre-releases count too, and the newest of all is the one found.
        // |quiet|: when the app opens. Without network there is nothing to tell.
        void Check(bool beta, bool quiet = false);
        bool Beta() const { return beta_.load(); }  // as in the last Check()
        void Download();  // the release found by Check()
        void Cancel() { cancel_.store(true); }
        void Stop();      // cancels and joins; call before the sockets close
        Snapshot Get() const;
        State GetState() const;  // without copying the rest

        // Where this app is on the card. |argv0| is not a file there in an emulator
        // or when sent by nxlink: the new version then goes to the usual folder.
        static void SetSelf(const char *argv0);
        static bool KnowsSelf();
        static std::string Target();

        // False: a download would not change what opens next time.
        static bool CanReplace();
        static void Accept();  // the downloaded version replaces this one on the way out, and opens
        // Same, but without opening again. If the app is closed by the console, which does
        // not wait for Finish(), ApplyPending() does it on the next start.
        static void SetPending(bool on, const Snapshot &ready);
        static bool ApplyPending();  // the first thing main() does; true: leave, the new one opens
        static void Finish();        // the last one

        // A version that came by the web connection: it is received in UploadFile(), and
        // takes the place of this one even if it is older. This one stays beside it, as ".bak".
        static std::string UploadFile();   // only once it is known to be good; until then, with ".part"
        static bool CheckUpload(const std::string &path, std::string &version);  // false: it is not a whole NewBrew
        static bool AcceptUpload();                     // like Accept(); false: it is not there

        // What the last Finish() did: "" = nothing to tell, "ok", "elsewhere" (this is
        // still the old one) or "failed". Clears what a canceled update left behind.
        // |keep_part|: what was being downloaded goes on from there.
        static std::string TakeResult(bool keep_part);

    private:
        void Start(void (Updater::*job)());
        void RunCheck();
        void RunDownload();
        void Fail(Problem p, const std::string &detail = "");
        void Set(State s);

        std::thread        worker_;
        std::atomic<bool>  cancel_{false}, quiet_{false}, beta_{false};
        mutable std::mutex mtx_;  // guards the two below
        Snapshot           now_;
        std::string        url_, sha256_;
};

// 1, 0 or -1 as |a| is newer than, the same as or older than |b|:
// "1.10.0" > "1.10.0-beta.10" > "1.10.0-beta.2" > "1.9".
int CompareVersions(const std::string &a, const std::string &b);

}
