#include <install/InstallManager.hpp>
#include <install/StreamInstallEngine.hpp>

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
        warning.clear();
    }
    state.store(State::Running);
    worker = std::thread([this, req] { run(req); });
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
    s.warning = warning;
    return s;
}

void InstallManager::run(const Request &req) {
    const InstallResult result = StreamInstallFromUrl({req.url, req.http_opts, req.install_config},
        [this](const InstallProgress &p) {
            bytes_done.store(p.bytes_done);
            bytes_total.store(p.bytes_total);
        },
        [this] { return cancel_flag.load(); });
    {
        std::lock_guard<std::mutex> lk(str_mtx);
        error   = result.success ? "" : result.error_message;
        warning = result.warning;
    }
    state.store(result.success ? State::Done : State::Failed);
    busy.store(false);
}

}
