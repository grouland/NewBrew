#include <install/InstallManager.hpp>
#include <install/Leftovers.hpp>
#include <install/StreamInstallEngine.hpp>

#include <exception>

namespace pinx::install {

InstallManager::~InstallManager() {
    shutdown();
}

bool InstallManager::start(const Request &req) {
    bool expected = false;
    if(!busy.compare_exchange_strong(expected, true)) return false;
    if(worker.joinable()) worker.join();

    cancel_flag.store(false);
    bytes_done.store(0);
    bytes_total.store(0);
    {
        std::lock_guard<std::mutex> lk(str_mtx);
        error.clear();
        problem = Problem::None;
        kept = false;
        notices.clear();
    }
    state.store(State::Running);
    worker = std::thread([this, req] {
        try { run(req); }
        catch(const std::exception &e) {  // memory, for the most part
            {
                std::lock_guard<std::mutex> lk(str_mtx);
                error   = e.what();
                problem = Problem::Memory;
            }
            state.store(State::Failed);
            busy.store(false);
        }
    });
    return true;
}

bool InstallManager::tidy(std::vector<std::string> keep_urls) {
    bool expected = false;
    if(!busy.compare_exchange_strong(expected, true)) return false;
    if(worker.joinable()) worker.join();
    worker = std::thread([this, keep_urls = std::move(keep_urls)] {
        try { leftovers::KeepOnly(keep_urls); } catch(const std::exception &) {}  // what is left goes the next time
        busy.store(false);
    });
    return true;
}

void InstallManager::cancel() {
    cancel_flag.store(true);
}

void InstallManager::shutdown() {
    cancel_flag.store(true);
    if(worker.joinable()) worker.join();
}

InstallManager::Snapshot InstallManager::snapshot() const {
    Snapshot s;
    s.busy        = busy.load();  // first: when it is off, all the rest is final
    s.state       = state.load();
    s.bytes_done  = bytes_done.load();
    s.bytes_total = bytes_total.load();
    std::lock_guard<std::mutex> lk(str_mtx);
    s.error   = error;
    s.problem = problem;
    s.kept    = kept;
    s.notices = notices;
    return s;
}

void InstallManager::run(const Request &req) {
    const InstallResult result = StreamInstallFromUrl({req.url, req.http_opts, req.install_config,
        [this](const InstallNotice &n) {
            std::lock_guard<std::mutex> lk(str_mtx);
            notices.push_back(n);
        }},
        [this](const InstallProgress &p) {
            bytes_done.store(p.bytes_done);
            bytes_total.store(p.bytes_total);
        },
        [this] { return cancel_flag.load(); });
    const bool goes_on = !result.success && leftovers::Kept(req.url) >= 8 * 1024 * 1024;  // less is not worth a word
    {
        std::lock_guard<std::mutex> lk(str_mtx);
        kept    = goes_on;
        error   = result.success ? "" : result.error_message;
        problem = result.problem;
    }
    state.store(result.success ? State::Done : State::Failed);
    busy.store(false);
}

}
