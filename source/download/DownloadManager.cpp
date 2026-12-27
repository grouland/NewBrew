#include <download/DownloadManager.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>

#include <download/FsGuard.hpp>
#include <download/Integrity.hpp>
#include <net/HttpClient.hpp>

namespace pinx::download {

using app::Problem;

namespace {

constexpr int kMaxRetries = 3, kRetryBaseMs = 1500;

}

DownloadManager::~DownloadManager() {
    shutdown();
}

bool DownloadManager::start(const Request &req) {
    bool expected = false;
    if(!busy.compare_exchange_strong(expected, true)) {
        return false;
    }

    if(worker.joinable()) {
        worker.join();
    }

    cancel_flag.store(false);
    state.store(State::Running);
    done.store(0);
    total.store(req.expected_size);
    {
        std::lock_guard<std::mutex> lock(str_mtx);
        error.clear();
        problem = Problem::None;
    }

    worker = std::thread(&DownloadManager::run, this, req);
    return true;
}

void DownloadManager::cancel() {
    cancel_flag.store(true);
}

void DownloadManager::shutdown() {
    cancel_flag.store(true);
    if(worker.joinable()) {
        worker.join();
    }
}

DownloadManager::Snapshot DownloadManager::snapshot() const {
    Snapshot s;
    s.state = state.load();
    s.done  = done.load();
    s.total = total.load();
    std::lock_guard<std::mutex> lock(str_mtx);
    s.error   = error;
    s.problem = problem;
    return s;
}

void DownloadManager::run(Request req) {
    const std::string part = req.dest_path + ".part";

    auto finish_fail = [&](Problem why, const std::string &msg, bool purge) {
        if(purge) {
            std::remove(part.c_str());
        }
        {
            std::lock_guard<std::mutex> lock(str_mtx);
            error   = msg;
            problem = why;
        }
        state.store(State::Failed);
        busy.store(false);
    };

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(req.dest_path).parent_path(), ec);

    std::uint64_t existing_part_size = 0;
    if(std::filesystem::exists(part, ec)) {
        existing_part_size = static_cast<std::uint64_t>(std::filesystem::file_size(part, ec));
        if(ec) existing_part_size = 0;
    }

    bool part_already_complete = false;
    if(req.expected_size > 0) {
        if(existing_part_size > req.expected_size) {
            std::remove(part.c_str());
            existing_part_size = 0;
        }
        part_already_complete = (existing_part_size == req.expected_size);

        const std::uint64_t remaining =
            req.expected_size > existing_part_size ? req.expected_size - existing_part_size : 0;
        const std::uint64_t freeb = FreeBytes("sdmc:/");
        if(freeb > 0 && freeb < remaining) {
            finish_fail(Problem::Space, "not enough free space on the SD card", false);  // goes on once there is room
            return;
        }
    }

    net::HttpOptions opts;
    opts.verify_tls         = req.verify_tls;
    opts.extra_headers      = req.headers;
    opts.connect_timeout_ms = 15000;

    net::DownloadResult dr;
    if(part_already_complete) {
        dr.success = true;
        dr.bytes   = existing_part_size;
        done.store(existing_part_size);
        total.store(existing_part_size);
    } else {
        std::uint64_t most = existing_part_size;
        for(int attempt = 0;;) {
            dr = net::Download(
                req.url, part, opts,
                [this](const net::DownloadProgress &p) {
                    done.store(p.downloaded);
                    if(p.total > 0) {
                        total.store(p.total);
                    }
                },
                [this]() { return cancel_flag.load(); });
            if(dr.success || cancel_flag.load() || !net::MayPass(dr.problem, dr.status_code)) break;
            // Each new try goes on from what arrived. While something does, they start over.
            if(dr.bytes > most) attempt = 0;
            else if(++attempt > kMaxRetries) break;
            most = std::max(most, dr.bytes);
            for(int ms = kRetryBaseMs << std::max(0, attempt - 1); ms > 0 && !cancel_flag.load(); ms -= 100)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if(cancel_flag.load()) break;
        }
    }

    // The part stays, to continue later.
    auto finish_canceled = [&] {
        state.store(State::Canceled);
        busy.store(false);
    };
    if(cancel_flag.load()) {
        finish_canceled();
        return;
    }
    if(!dr.success) {
        finish_fail(dr.problem == Problem::None ? Problem::Other : dr.problem, dr.error.empty() ? "download failed" : dr.error, false);
        return;
    }

    state.store(State::Verifying);
    if(!req.expected_sha256.empty()) {
        const std::string got = Sha256File(part, [this] { return cancel_flag.load(); });
        if(cancel_flag.load()) {
            finish_canceled();
            return;
        }
        if(got.empty() || got != req.expected_sha256) {
            finish_fail(Problem::Damaged, "integrity check failed (sha256 mismatch)", true);
            return;
        }
    }
    else if(req.expected_size > 0 && dr.bytes != req.expected_size) {
        finish_fail(Problem::Damaged, "size mismatch (expected " + std::to_string(req.expected_size) +
                    ", got " + std::to_string(dr.bytes) + ")", true);
        return;
    }

    std::remove(req.dest_path.c_str());
    std::filesystem::rename(part, req.dest_path, ec);
    if(ec) {
        finish_fail(Problem::Storage, "could not finalize file: " + ec.message(), false);
        return;
    }

    state.store(State::Done);
    busy.store(false);
}

}
