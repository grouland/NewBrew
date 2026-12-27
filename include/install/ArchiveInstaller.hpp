#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <install/InstallTypes.hpp>
#include <net/HttpClient.hpp>

namespace pinx::install {

// Paths from the root of the card, without "sdmc:/".
bool SafePath(const std::string &path);       // no way out of the folder, no odd names
bool ProtectedPath(const std::string &path);  // the system, the custom firmware, this app

// Where a downloaded .nro goes, by the name of its file.
std::string NroPlace(const std::string &filename);

// Files over 4 GB only fit a FAT32 card when they are created this way, before writing.
bool ReserveFile(const std::string &path, std::uint64_t size);

// Written aside and renamed: a failure never leaves half a file in place.
using FileSink = std::function<bool(const void *, std::size_t)>;
bool PlaceFile(const std::string &path, std::uint64_t size, const std::function<bool(const FileSink &)> &produce);

// What happens to a file after it is downloaded, on a worker thread:
//   .zip, .rar, .7z with packages (NSP, NSZ, XCI, XCZ): each one is unpacked and
//   installed (or saved, see InstallConfig::folder);
//   the same with homebrew: its files go to sdmc:/switch, or where the archive says
//   (one with both has the packages installed first);
//   .nro: goes to its own folder in sdmc:/switch.
//   .zip of a homebrew, with |url|: unpacked while it arrives, without being saved. It goes
//   aside, and changes places with what was there only when it is whole.
// Every file is checked (CRC-32 in archives, SHA-256 in packages). An archive
// with none of that is left alone: Done, with |installed| false.
class ArchiveInstaller {
    public:
        // Streaming, Ready (waits for Place()) and Unfit (it has to be downloaded first) are
        // only of what has a |url|.
        enum class State { Idle, Streaming, Ready, Unpacking, Installing, Cleaning, Done, Failed, Canceled, Unfit };

        struct Request {
            std::string   path;
            InstallConfig install_config;
            std::string   url, edition;         // to unpack while it arrives: |path| is where it would be saved
            net::HttpOptions http;              // of |url|
            bool          remove_after = true;  // the downloaded file, once all of it is in place
        };

        struct Snapshot {
            State         state = State::Idle;
            std::uint64_t done = 0, total = 0;
            std::uint32_t part = 0, parts = 1;  // package being handled, from 0
            bool          installed = false;
            std::string   where;           // folder of the homebrew; empty for packages
            std::string   error, warning;  // in English, like the other managers
            Problem       problem = Problem::None;  // why it failed
            std::vector<InstallNotice> notices;     // of the packages in it
        };

        ArchiveInstaller() = default;
        ~ArchiveInstaller() { shutdown(); }

        static bool Handles(const std::string &filename);

        bool start(const Request &req);  // false while the previous one is running
        void Place() { may_place.store(true); }
        void cancel() { cancel_flag.store(true); }
        void shutdown();                 // cancel + join (call before app exit)
        Snapshot snapshot() const;

        // What an unfinished one of |path| has on the card, in bytes; and erasing that, which
        // is not for while it runs.
        static std::uint64_t Streamed(const std::string &path);
        void ForgetStream(const std::string &path);

    private:
        void run(Request req);  // without a |path| it only cleans up
        State Stream(const Request &req);
        State Homebrew(const Request &req);
        State Archive(const Request &req);
        void Remove(const Request &req);  // the downloaded file
        State Fail(const std::string &msg, Problem why);

        std::thread                worker;
        std::atomic<bool>          cancel_flag{false}, busy{false}, may_place{false};
        std::atomic<State>         state{State::Idle};
        std::atomic<std::uint64_t> done{0}, total{0};
        std::atomic<std::uint32_t> part{0}, parts{1};

        mutable std::mutex str_mtx;
        bool               installed = false;
        Problem            problem = Problem::None;
        std::vector<InstallNotice> notices;
        std::string        where, error, warning;
};

}
