#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <install/InstallTypes.hpp>
#include <net/HttpClient.hpp>

namespace pinx::install {

// Installs one package at a time, straight from the server, on a worker thread. The
// waiting line is in TransferQueue.
class InstallManager {
    public:
        enum class State { Idle, Running, Done, Failed };

        struct Request {
            std::string      url;
            net::HttpOptions http_opts;
            InstallConfig    install_config;
        };

        struct Snapshot {
            State         state       = State::Idle;
            std::uint64_t bytes_done  = 0;
            std::uint64_t bytes_total = 0;
            bool          busy        = false;  // goes off after |state| says how it ended
            std::string   error;
            Problem       problem = Problem::None;
            bool          kept = false;  // it failed, and the next try goes on from there
            std::vector<InstallNotice> notices;  // also while it runs
        };

        InstallManager() = default;
        ~InstallManager();

        bool start(const Request &req);  // false while another one is going on
        // Deletes what installations of any other package left halfway in the console.
        bool tidy(std::vector<std::string> keep_urls);  // the same
        void cancel();
        void shutdown();                 // cancel + join (call before app exit)
        Snapshot snapshot() const;

    private:
        void run(const Request &req);

        std::thread                worker;
        std::atomic<bool>          cancel_flag{false};
        std::atomic<bool>          busy{false};
        std::atomic<State>         state{State::Idle};
        std::atomic<std::uint64_t> bytes_done{0};
        std::atomic<std::uint64_t> bytes_total{0};

        mutable std::mutex str_mtx;  // guards what is below
        std::string        error;
        Problem            problem = Problem::None;
        bool               kept = false;
        std::vector<InstallNotice> notices;
};

}
