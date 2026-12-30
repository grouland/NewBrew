#include <download/DownloadManager.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>

#include <download/FsGuard.hpp>
#include <download/Integrity.hpp>
#include <install/Pipeline.hpp>
#include <net/HttpClient.hpp>

#include <sys/stat.h>

namespace pinx::download {

using app::Problem;

namespace {

constexpr int kMaxRetries = 3, kRetryBaseMs = 1500;

std::uint64_t SizeOf(const std::string &path) {
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && st.st_size > 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
}

// Goes on from what |part| has, on several connections, while another thread writes to
// the card. The file only grows in order: its size is always where to go on from.
net::DownloadResult Fetch(const std::string &url, const std::string &part, net::HttpOptions opts,
                          const std::function<void(const net::DownloadProgress &)> &on_progress,
                          const std::function<bool()> &on_cancel) {
    const std::uint64_t had = SizeOf(part);
    net::DownloadResult res;
    res.bytes   = had;
    res.problem = Problem::Storage;
    std::FILE *f = std::fopen(part.c_str(), had > 0 ? "ab" : "wb");
    if(f == nullptr) { res.error = "cannot open destination file"; return res; }
    std::setvbuf(f, nullptr, _IONBF, 0);  // it comes in large blocks

    opts.cancel = on_cancel;
    net::StreamResult r;
    bool written = false;
    try {
        install::WriteBehind out([f](const std::uint8_t *d, std::size_t n) { return std::fwrite(d, 1, n, f) == n; }, UINT64_MAX);
        const auto read = [&] {
            try {
                r = net::HttpStreamParts(url, had, 0,
                    [&](const void *d, std::size_t n) { return out.Write(static_cast<const std::uint8_t *>(d), n); }, opts,
                    [&](std::uint64_t got, std::uint64_t total) { on_progress({had + got, total > 0 ? had + total : 0}); });
            } catch(const std::exception &e) {
                r = {};
                r.error   = e.what();
                r.problem = Problem::Memory;
            }
        };
        install::CoreThread network;
        if(network.Start(read, 1)) network.Join();
        else read();
        written = out.Finish();
    } catch(const std::exception &e) {
        r.success = false;
        r.error   = e.what();
        r.problem = Problem::Memory;
        written   = true;
    }
    written = std::fclose(f) == 0 && written;
    // It knows each way in which a server may refuse to go on, and when to start over.
    if(!r.success && r.bytes == 0 && r.problem == Problem::Server && !on_cancel()) return net::Download(url, part, opts, on_progress, on_cancel);

    res.bytes       = SizeOf(part);
    res.success     = r.success && written;
    res.status_code = r.status_code;
    res.error       = written ? r.error : "could not write to the SD card";
    res.problem     = written ? r.problem : Problem::Storage;
    return res;
}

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

    worker = std::thread([this, req] {
        try { run(req); }
        catch(const std::exception &e) {  // memory, for the most part
            {
                std::lock_guard<std::mutex> lock(str_mtx);
                error   = e.what();
                problem = Problem::Memory;
            }
            state.store(State::Failed);
            busy.store(false);
        }
    });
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

    std::uint64_t existing_part_size = SizeOf(part);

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
            dr = Fetch(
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
