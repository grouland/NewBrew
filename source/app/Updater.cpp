#include <app/Updater.hpp>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>
#include <switch.h>

#include <app/Config.hpp>
#include <download/FsGuard.hpp>
#include <download/Integrity.hpp>
#include <net/HttpClient.hpp>

namespace pinx::app {
namespace {

namespace fs = std::filesystem;

constexpr char kRelease[] = "https://api.github.com/repos/grouland/NewBrew/releases/latest";
constexpr char kFiles[]   = "https://github.com/grouland/NewBrew/releases/download/";
constexpr char kTag[]     = "newbrew-v";
constexpr char kAsset[]   = "NewBrew.nro";

std::string g_self;            // "" when unknown
bool        g_accepted = false, g_pending = false;

std::string NewFile()    { return Updater::Target() + ".new"; }
std::string OldFile()    { return Updater::Target() + ".old"; }
std::string ResultFile() { return Config::Dir() + "/update.txt"; }
std::string PendingFile() { return Config::Dir() + "/update.pending"; }  // size and version of NewFile()

// The new version in the place of this one; if it cannot be, this one stays.
bool Replace() {
    std::error_code ec;
    const std::string target = Updater::Target();
    const bool had = fs::exists(target, ec);
    // The current one only goes away once the new one is in its place.
    fs::remove(OldFile(), ec);
    ec.clear();
    if(had) fs::rename(target, OldFile(), ec);
    if(!ec) {
        fs::rename(NewFile(), target, ec);
        std::error_code undo;
        if(ec && had) fs::rename(OldFile(), target, undo);
        else fs::remove(OldFile(), undo);
    }
    std::ofstream(ResultFile(), std::ios::trunc) << (ec ? "failed" : "ok " APP_VERSION);
    return !ec;
}

void OpenNext() {
    const std::string target = Updater::Target();
    if(Updater::KnowsSelf() && envHasNextLoad()) envSetNextLoad(target.c_str(), ("\"" + target + "\"").c_str());
}

// Its header says that it is an app, and how long it is without the icon and the romfs.
bool IsNro(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    NroHeader h{};
    in.seekg(sizeof(NroStart));
    in.read(reinterpret_cast<char *>(&h), sizeof(h));
    std::error_code ec;
    return in.good() && h.magic == NROHEADER_MAGIC && h.size <= fs::file_size(path, ec) && !ec;
}

std::string ReleaseUrl() {
#ifdef PNX_TEST_INPUT
    std::string url;
    if(std::ifstream in(Config::Dir() + "/teste_atualizacao.txt"); in >> url) return url;
#endif
    return kRelease;
}

bool FromTest() { return ReleaseUrl() != kRelease; }

}

int CompareVersions(const std::string &a, const std::string &b) {
    const char *p = a.c_str(), *q = b.c_str();
    while(*p || *q) {
        char *pe = nullptr, *qe = nullptr;
        const unsigned long x = std::strtoul(p, &pe, 10), y = std::strtoul(q, &qe, 10);
        if(x != y) return x > y ? 1 : -1;
        p = *pe ? pe + 1 : pe;
        q = *qe ? qe + 1 : qe;
    }
    return 0;
}

// ---- Thread -----------------------------------------------------------------

void Updater::Start(void (Updater::*job)()) {
    if(worker_.joinable()) worker_.join();  // it ended: Check() and Download() look at the state
    cancel_.store(false);
    worker_ = std::thread(job, this);
}

void Updater::Stop() {
    cancel_.store(true);
    if(worker_.joinable()) worker_.join();
}

Updater::Snapshot Updater::Get() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return now_;
}

Updater::State Updater::GetState() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return now_.state;
}

void Updater::Set(State s) {
    std::lock_guard<std::mutex> lk(mtx_);
    now_.state   = s;
    now_.problem = Problem::None;
    now_.detail.clear();
}

void Updater::Fail(Problem p, const std::string &detail) {
    std::lock_guard<std::mutex> lk(mtx_);
    if(quiet_.load() && now_.state == State::Checking) { now_.state = State::Idle; return; }
    now_.state   = State::Failed;
    now_.problem = p;
    now_.detail  = detail;
}

void Updater::Check(bool quiet) {
    const State s = Get().state;
    if(s == State::Checking || s == State::Downloading) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        now_ = {};
        now_.state = State::Checking;
    }
    quiet_.store(quiet);
    Start(&Updater::RunCheck);
}

void Updater::RunCheck() {
    net::HttpOptions opts;
    opts.verify_tls      = !FromTest();
    opts.stall_timeout_s = 20;
    opts.extra_headers   = {"Accept: application/vnd.github+json"};
    opts.cancel          = [this] { return cancel_.load(); };
    const auto res = net::Get(ReleaseUrl(), opts);
    if(cancel_.load()) { Set(State::Idle); return; }
    if(!res.success) { Fail(res.bad_tls ? Problem::Certificate : Problem::Network, res.error); return; }

    const auto j = nlohmann::json::parse(res.body, nullptr, false);
    const auto text = [](const nlohmann::json &o, const char *key) {
        return o.is_object() && o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : std::string();
    };
    const std::string tag = text(j, "tag_name");
    if(tag.rfind(kTag, 0) != 0) { Fail(Problem::Answer); return; }
    const std::string version = tag.substr(std::strlen(kTag));
    if(CompareVersions(version, APP_VERSION) <= 0) { Set(State::Latest); return; }

    if(j.contains("assets") && j["assets"].is_array()) for(const auto &a : j["assets"]) {
        if(text(a, "name") != kAsset) continue;
        const std::string url = text(a, "browser_download_url"), digest = text(a, "digest");
        const bool ours = url.rfind(kFiles, 0) == 0 || FromTest();
        // An app that cannot be checked is not installed.
        if(!ours || digest.size() != 71 || digest.rfind("sha256:", 0) != 0 || !a.contains("size") || !a["size"].is_number_unsigned()) break;
        std::lock_guard<std::mutex> lk(mtx_);
        url_         = url;
        sha256_      = digest.substr(7);
        now_.version = version;
        now_.notes   = text(j, "body");
        now_.size    = a["size"].get<std::uint64_t>();
        now_.state   = State::Available;
        return;
    }
    Fail(Problem::Answer);
}

void Updater::Download() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const bool again = now_.state == State::Failed && !url_.empty() && !now_.version.empty();
        if(now_.state != State::Available && !again) return;
        now_.state   = State::Downloading;
        now_.problem = Problem::None;
        now_.done    = 0;
    }
    Start(&Updater::RunDownload);
}

void Updater::RunDownload() {
    const Snapshot want = Get();
    std::string url, sha256;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        url    = url_;
        sha256 = sha256_;
    }
    const std::string part = NewFile() + ".part";
    std::error_code ec;
    fs::create_directories(fs::path(part).parent_path(), ec);
    // What a try before this one left is continued, unless it is of another version.
    const std::string mark = Config::Dir() + "/update.part";
    std::string of;
    if(std::ifstream in(mark); in >> of, of != sha256) {
        in.close();
        fs::remove(part, ec);
        ec.clear();
        std::ofstream(mark, std::ios::trunc) << sha256;
    }
    std::uint64_t have = fs::exists(part, ec) ? static_cast<std::uint64_t>(fs::file_size(part, ec)) : 0;
    if(ec || have >= want.size) { fs::remove(part, ec); have = 0; }
    const std::uint64_t free = download::FreeBytes("sdmc:/");
    // Both versions are on the card for a while.
    if(free > 0 && free < want.size - have + (1 << 20)) { Fail(Problem::Space); return; }

    net::HttpOptions opts;
    opts.verify_tls = !FromTest();
    const auto res = net::Download(url, part, opts,
        [this](const net::DownloadProgress &p) {
            std::lock_guard<std::mutex> lk(mtx_);
            now_.done = p.downloaded;
        },
        [this] { return cancel_.load(); });
    if(cancel_.load()) { Set(State::Available); return; }
    if(!res.success) { Fail(res.bad_tls ? Problem::Certificate : Problem::Network, res.error); return; }

    const std::string got = download::Sha256File(part, [this] { return cancel_.load(); });
    if(cancel_.load()) { Set(State::Available); return; }
    if(got != sha256 || !IsNro(part)) {
        fs::remove(part, ec);
        Fail(Problem::Damaged);
        return;
    }
    fs::remove(NewFile(), ec);
    fs::rename(part, NewFile(), ec);
    std::error_code gone;
    fs::remove(mark, gone);
    if(ec) { Fail(Problem::File, ec.message()); return; }
    Set(State::Ready);
}

// ---- Replacing the app ----------------------------------------------------------

void Updater::SetSelf(const char *argv0) {
    std::string path = argv0 ? argv0 : "";
    if(path.rfind("/", 0) == 0) path = "sdmc:" + path;
    std::string end = path.size() > 4 ? path.substr(path.size() - 4) : "";
    for(char &c : end) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::error_code ec;
    if(path.rfind("sdmc:/", 0) == 0 && end == ".nro" && fs::is_regular_file(path, ec)) g_self = path;
}

bool Updater::KnowsSelf() { return !g_self.empty(); }
std::string Updater::Target() { return g_self.empty() ? Config::Dir() + "/" + kAsset : g_self; }
bool Updater::CanReplace() { return KnowsSelf() || FromTest(); }
void Updater::Accept() { g_accepted = true; }

void Updater::SetPending(bool on, const Snapshot &ready) {
    if(on == g_pending) return;
    g_pending = on;
    std::error_code ec;
    if(on) std::ofstream(PendingFile(), std::ios::trunc) << ready.size << " " << ready.version;
    else fs::remove(PendingFile(), ec);
}

bool Updater::ApplyPending() {
    std::uintmax_t size = 0;
    std::string version;
    {
        std::ifstream in(PendingFile());
        if(!in.is_open()) return false;
        in >> size >> version;
    }
    std::error_code ec;
    fs::remove(PendingFile(), ec);  // first: whatever happens, it is not tried again
    if(ec || !KnowsSelf() || !envHasNextLoad() || CompareVersions(version, APP_VERSION) <= 0) return false;
    if(fs::file_size(NewFile(), ec) != size || ec || !IsNro(NewFile())) return false;
    if(!Replace()) return false;
    OpenNext();
    return true;  // also without it: this one can no longer read its own images
}

void Updater::Finish() {
    if(!g_accepted && !g_pending) return;
    std::error_code ec;
    fs::remove(PendingFile(), ec);
    // Leaving on its own, the user goes back to hbmenu, or to what was asked to open.
    if(Replace() && g_accepted) OpenNext();
}

std::string Updater::TakeResult(bool keep_part) {
    std::error_code ec;
    fs::remove(NewFile(), ec);
    if(!keep_part) fs::remove(NewFile() + ".part", ec);
    std::string what, from;
    {
        std::ifstream in(ResultFile());
        if(!in.is_open()) return "";
        in >> what >> from;
    }
    fs::remove(ResultFile(), ec);
    if(what != "ok") return "failed";
    return from == APP_VERSION ? "elsewhere" : "ok";
}

}
