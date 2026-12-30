#include <ui/TransferQueue.hpp>

#include <algorithm>
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>

#include <nlohmann/json.hpp>

#include <app/Files.hpp>
#include <install/NcmWrapper.hpp>

namespace pinx::ui {
namespace {

using IState = pinx::install::InstallManager::State;
using DState = pinx::download::DownloadManager::State;
using AState = pinx::install::ArchiveInstaller::State;
using Stage  = Transfer::Stage;
using pinx::app::Problem;

const std::string kFolder = "sdmc:/switch/NewBrew/downloads/";
const std::string kKept   = "sdmc:/switch/NewBrew/queue.json";
constexpr double  kSettle = 15;  // seconds before the first save: see Restore()

double Now() {
    return static_cast<double>(armTicksToNs(armGetSystemTick())) / 1e9;
}

// DownloadManager resumes whatever ".part" has the file name. Two catalogs may use the
// same name for different files, and a store may put a new version at the same address:
// both are kept beside it, and a part of something else is thrown away. They stay with a
// complete archive until it is installed, so trying again does not download it again.
std::string OriginPath(const std::string &filename) { return kFolder + filename + ".part.url"; }

std::string Edition(const Entry &e) { return e.sha256.empty() ? e.version : e.sha256; }

bool SameOrigin(const Entry &e, bool &known) {
    std::string url, edition;
    std::ifstream in(OriginPath(e.filename));
    std::getline(in, url);
    const bool told = static_cast<bool>(std::getline(in, edition));  // not up to 1.5.9
    known = !url.empty();
    return url == e.url && (!told || edition == Edition(e));
}

void KeepPartOf(const Entry &e) {
    bool known = false;
    if(SameOrigin(e, known)) return;
    if(known) std::remove((kFolder + e.filename + ".part").c_str());
    std::ofstream(OriginPath(e.filename), std::ios::trunc) << e.url << "\n" << Edition(e);
}

// Without an installer, a package becomes a file the emulator can list.
pinx::install::InstallConfig ConfigFor(const Transfer &t) {
    pinx::install::InstallConfig c;
    c.dest_storage_id = t.to_nand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
    c.keep_parts      = t.install;  // what comes out of an archive is there only for a moment
    if(pinx::install::CanInstall()) return c;
    c.folder = pinx::install::kGamesFolder;
    // Named after the game: the file of a catalog is often only its ID.
    const Entry &e = *t.entry;
    const std::string &original_name = e.storage_title.empty() ? e.name : e.storage_title;
    std::size_t cut = std::min<std::size_t>(original_name.size(), 120);
    while(cut > 0 && cut < original_name.size() && (static_cast<unsigned char>(original_name[cut]) & 0xC0) == 0x80) --cut;  // whole letters
    std::string name = original_name.substr(0, cut);
    if(e.match_id != 0 && original_name.find('[') == std::string::npos) {
        char id[24];
        std::snprintf(id, sizeof(id), " [%016llX]", static_cast<unsigned long long>(e.match_id));
        name += id;
    }
    for(char &ch : name) if(static_cast<unsigned char>(ch) < 0x20 || std::string_view("/\\:*?\"<>|~").find(ch) != std::string_view::npos) ch = '_';
    c.file_name = name;
    return c;
}

// What the queue remembers after the app is closed: what is still to be done and the
// packages that failed, which may have a good part of them in the console.
bool Lasts(const Transfer &t) { return t.Pending() || (t.install && t.state == Transfer::State::Failed); }

// Something small is there in less time than its directory takes to be asked for.
constexpr std::uint64_t kLiveFrom = 16ull * 1024 * 1024;

// A zip that may be unpacked while it arrives. What already has a part of the file goes on
// with it, and a checksum of the whole file needs the file.
bool MayStream(const Entry &e) {
    if(e.format != "zip" || !e.sha256.empty() || e.size < kLiveFrom) return false;
    struct stat st{};
    bool known = false;
    return stat((kFolder + e.filename + ".part").c_str(), &st) != 0 || st.st_size <= 0 || !SameOrigin(e, known);
}

// Bytes of the complete file of |e|, when it is there and only needs installing.
std::uint64_t ReadyArchive(const Entry &e) {
    struct stat st{};
    bool known = false;
    if(!pinx::install::ArchiveInstaller::Handles(e.filename) || !SameOrigin(e, known)) return 0;
    if(stat((kFolder + e.filename).c_str(), &st) != 0 || st.st_size <= 0) return 0;
    const auto size = static_cast<std::uint64_t>(st.st_size);
    return e.size_authoritative && e.size > 0 && e.size != size ? 0 : size;
}

}

std::vector<Transfer::Step> Transfer::Steps() const {
    if(install || live) return {Step::Stream};
    std::vector<Step> out{Step::Download};
    if(!pinx::install::ArchiveInstaller::Handles(entry->filename)) return out;
    if(entry->format != "nro") out.push_back(Step::Extract);
    out.push_back(Step::Install);
    if(remove_after) out.push_back(Step::Clean);
    return out;
}

Transfer::Step Transfer::Current() const {
    if(install || live) return Step::Stream;
    switch(stage) {
        case Stage::Unpacking:  return entry->format == "nro" ? Step::Install : Step::Extract;
        case Stage::Installing: return Step::Install;
        case Stage::Cleaning:   return Step::Clean;
        default:                return Step::Download;
    }
}

double Transfer::Overall() const {
    if(state == State::Done) return 1;
    const double ratio = std::min(1.0, Ratio());
    const auto steps = Steps();
    if(steps.size() == 1) return ratio;
    // The download is most of the wait. Each step ends where the next begins.
    constexpr double kDownload = 0.6, kExtract = 0.75, kInstall = 0.95;
    const bool nro = entry->format == "nro";
    const double end = remove_after ? kInstall : 1.0;
    switch(stage) {
        case Stage::Transferring:   return kDownload * ratio;
        case Stage::Verifying:
        case Stage::WaitingInstall: return kDownload;
        case Stage::Cleaning:       return kInstall;
        default: break;
    }
    if(nro) return kDownload + (end - kDownload) * ratio;
    const bool installing = stage == Stage::Installing;
    if(parts <= 1) return installing ? kExtract + (end - kExtract) * ratio : kDownload + (kExtract - kDownload) * ratio;
    // Several packages: unpacked and installed in turns.
    return kDownload + (end - kDownload) * (part + (installing ? 0.5 : 0.0) + ratio / 2) / parts;
}

bool TransferQueue::Add(const EntryRef &entry) {
    // The name comes from the store, and may not lead out of the folder of downloads.
    if(!entry->is_installable && (entry->filename.empty() || entry->filename.find_first_of("/\\") != std::string::npos)) return false;
    if(const TransferRef old = Find(entry->url)) {
        if(old->Pending()) return false;
        items_.erase(std::find(items_.begin(), items_.end(), old));
    }
    auto t = std::make_shared<Transfer>();
    t->entry   = entry;
    t->install = entry->is_installable;
    t->to_nand = config_->install_to_nand && pinx::install::CanInstall();  // for what an archive may bring, too
    t->remove_after = config_->delete_after_install;
    items_.push_back(std::move(t));
    return true;
}

void TransferQueue::Cancel(const TransferRef &t, bool delete_file) {
    if(t->state == Transfer::State::Waiting) {
        // It may be gone already: the page can change the line with a question open here.
        if(std::erase(items_, t) > 0) tidy_ = tidy_ || t->install;
    } else if(t->state == Transfer::State::Active) {
        t->cancel_requested = true;
        t->delete_on_cancel = delete_file;
        if(t->install) installer_->cancel();
        else if(!t->live && t->stage <= Stage::Verifying) downloader_->cancel();
        else archives_.cancel();
    }
}

void TransferQueue::Remove(const TransferRef &t) {
    if(t->Pending()) return;
    std::erase(items_, t);
    tidy_ = tidy_ || t->install;
}

bool TransferQueue::Retry(const TransferRef &t) {
    if(t->state != Transfer::State::Failed && t->state != Transfer::State::Canceled) return false;
    const bool nand = t->to_nand;
    if(!Add(t->entry)) return false;
    items_.back()->to_nand = nand;  // where the first part already is
    return true;
}

void TransferQueue::Move(const TransferRef &t, int by) {
    const s32 n = static_cast<s32>(items_.size()), at = static_cast<s32>(std::find(items_.begin(), items_.end(), t) - items_.begin());
    if(at == n || t->state != Transfer::State::Waiting) return;
    for(s32 i = at + by; i >= 0 && i < n; i += by) {
        if(items_[i]->state != Transfer::State::Waiting) continue;
        std::swap(items_[i], items_[at]);
        return;
    }
}

void TransferQueue::PutFirst(const TransferRef &t) {
    const auto at = std::find(items_.begin(), items_.end(), t);
    if(at == items_.end() || t->state != Transfer::State::Waiting) return;
    const auto first = std::find_if(items_.begin(), at, [](const TransferRef &o) { return o->state == Transfer::State::Waiting; });
    std::rotate(first, at, at + 1);
}

void TransferQueue::CancelAll() {
    std::erase_if(items_, [](const TransferRef &t) { return t->state == Transfer::State::Waiting; });
    for(const auto &t : Active()) Cancel(t);
}

TransferRef TransferQueue::Find(const std::string &url) const {
    for(auto it = items_.rbegin(); it != items_.rend(); ++it)
        if((*it)->entry->url == url) return *it;
    return nullptr;
}

TransferRef TransferQueue::Find(const Entry &item) const {
    if(item.options.empty()) return Find(item.url);
    TransferRef best;
    for(const auto &o : item.options)
        if(const TransferRef t = Find(o->url); t && (!best || t->Rank() > best->Rank())) best = t;
    return best;
}

std::vector<TransferRef> TransferQueue::With(std::initializer_list<Transfer::State> states) const {
    std::vector<TransferRef> out;
    for(const auto &t : items_)
        if(std::find(states.begin(), states.end(), t->state) != states.end()) out.push_back(t);
    return out;
}

std::vector<TransferRef> TransferQueue::Active() const {
    std::vector<TransferRef> out;
    for(const auto &lane : lanes_) if(lane.item) out.push_back(lane.item);
    return out;
}

std::size_t TransferQueue::PendingCount() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const TransferRef &t) { return t->Pending(); }));
}

void TransferQueue::Tick() {
    if(tidy_ && Tidy()) tidy_ = false;
    for(std::size_t i = 0; i < lanes_.size(); ++i) {
        const bool install = i == 0;
        if(lanes_[i].item) install ? PollInstall(lanes_[i]) : PollDownload(lanes_[i]);
        if(!lanes_[i].item) StartNext(lanes_[i], install);
    }
    if(leaving_ || Now() - opened_ < kSettle) return;
    if(std::string now = PendingUrls(); now != kept_) {
        Write();
        kept_ = std::move(now);
    }
}

// ---- Between sessions -----------------------------------------------------------

std::string TransferQueue::PendingUrls() const {
    std::string out;
    for(const auto &t : items_) if(Lasts(*t)) out += (t->Pending() ? "" : "!") + t->entry->url + "\n";
    return out;
}

// What an installation left in the console belongs to who may still go on from it.
bool TransferQueue::Tidy() {
    if(leaving_ || lanes_[0].item || (lanes_[1].item && lanes_[1].item->stage >= Stage::Unpacking)) return false;
    std::vector<std::string> keep;
    for(const auto &t : items_) if(t->install && Lasts(*t)) keep.push_back(t->entry->url);
    return installer_->tidy(std::move(keep));
}

void TransferQueue::Write(bool only_failed) const {
    using json = nlohmann::json;
    json list = json::array();
    for(const auto &t : items_) {
        if(!Lasts(*t) || (only_failed && t->Pending())) continue;
        const Entry &e = *t->entry;
        json o = {{"url", e.url}, {"name", e.name}, {"filename", e.filename}, {"format", e.format}, {"version", e.version},
                  {"sha256", e.sha256}, {"icon", e.icon_url}, {"publisher", e.publisher}, {"catalog", e.catalog},
                  {"size", e.size}, {"exact", e.size_authoritative}, {"title_id", e.title_id}, {"match_id", e.match_id},
                  {"source", SourceKey(e.source)}, {"install", t->install}, {"nand", t->to_nand}};
        if(t->state == Transfer::State::Failed) { o["failed"] = static_cast<unsigned>(t->problem); o["error"] = t->error; o["kept"] = t->kept; }
        if(e.headers) o["headers"] = *e.headers;
        if(!e.storage_title.empty()) o["storage_title"] = e.storage_title;
        list.push_back(std::move(o));
    }
    if(list.empty()) { std::remove(kKept.c_str()); std::remove((kKept + ".bak").c_str()); return; }
    pinx::app::WriteWhole(kKept, list.dump(1, ' ', false, json::error_handler_t::replace));
}

std::size_t TransferQueue::Restore() {
    opened_ = Now();
    tidy_   = true;
    const auto list = nlohmann::json::parse(pinx::app::ReadWhole(kKept), nullptr, false);
    // It is only written again after a while: an item that brings the app down
    // right away does not come back every time.
    std::remove(kKept.c_str());
    std::remove((kKept + ".bak").c_str());
    if(!list.is_array()) return 0;
    std::size_t n = 0;
    for(const auto &o : list) {
        try {
            auto e = std::make_shared<Entry>();
            e->url       = o.at("url").get<std::string>();
            e->name      = o.at("name").get<std::string>();
            e->storage_title = o.value("storage_title", "");
            e->filename  = o.at("filename").get<std::string>();
            if(e->url.empty() || e->filename.empty() || e->filename.find_first_of("/\\") != std::string::npos || Find(e->url)) continue;
            e->format    = o.value("format", "");
            e->version   = o.value("version", "");
            e->sha256    = o.value("sha256", "");
            e->icon_url  = o.value("icon", "");
            e->publisher = o.value("publisher", "");
            e->catalog   = o.value("catalog", "");
            e->size      = o.value("size", std::uint64_t{0});
            e->title_id  = o.value("title_id", std::uint64_t{0});
            e->match_id  = o.value("match_id", std::uint64_t{0});
            e->size_authoritative = o.value("exact", false);
            // Up to 1.4.8 it only said whether it was a port.
            e->source    = ParseSource(o.value("source", "")).value_or(o.value("ports", true) ? Source::Ports : Source::Games);
            e->is_installable = o.value("install", false);
            e->key = e->match_name = Fold(e->name);
            if(o.contains("headers")) e->headers = std::make_shared<const std::vector<std::string>>(o["headers"].get<std::vector<std::string>>());
            if(!Add(e)) continue;
            items_.back()->to_nand = o.value("nand", false) && pinx::install::CanInstall();
            if(!o.contains("failed")) { ++n; continue; }
            items_.back()->state   = Transfer::State::Failed;
            items_.back()->problem = static_cast<Problem>(std::min(o.value("failed", 0u), static_cast<unsigned>(Problem::Other)));
            items_.back()->error   = o.value("error", "");
            items_.back()->kept    = o.value("kept", false);
        }
        catch(const std::exception &) {}  // written by hand or cut short
    }
    Write(true);  // these do not start by themselves
    return n;
}

void TransferQueue::Keep() {
    Write();
    leaving_ = true;
}

void TransferQueue::StartNext(Lane &lane, bool install) {
    // An archive that is ready goes before the next package.
    if(install && (hold_ || (lanes_[1].item && lanes_[1].item->stage >= Stage::WaitingInstall))) return;
    const auto it = std::find_if(items_.begin(), items_.end(), [&](const TransferRef &t) {
        return t->state == Transfer::State::Waiting && t->install == install;
    });
    if(it == items_.end()) return;
    const TransferRef t = *it;
    const Entry &e = *t->entry;
    std::uint64_t ready = 0;

    if(install) {
        pinx::install::InstallManager::Request req;
        req.url                            = e.url;
        req.http_opts.verify_tls           = false;
        req.http_opts.connect_timeout_ms   = 8000;
        if(e.headers) req.http_opts.extra_headers = *e.headers;
        req.install_config                 = ConfigFor(*t);
        if(!installer_->start(req)) return;  // still closing: tried again next frame
    } else if((ready = ReadyArchive(e)) == 0 && !t->no_live && config_->delete_after_install && MayStream(e)) {
        mkdir(kFolder.c_str(), 0777);
        pinx::install::ArchiveInstaller::Request req;
        req.path    = kFolder + e.filename;
        req.url     = e.url;
        req.edition = Edition(e);
        req.http.connect_timeout_ms = 15000;
        if(e.headers) req.http.extra_headers = *e.headers;
        if(!archives_.start(req)) return;
        t->live = true;
    } else if(ready == 0) {
        mkdir(kFolder.c_str(), 0777);
        pinx::download::DownloadManager::Request req;
        req.url             = e.url;
        req.dest_path       = kFolder + e.filename;
        req.expected_size   = e.size_authoritative ? e.size : 0;
        req.expected_sha256 = e.sha256;
        req.verify_tls      = false;
        if(e.headers) req.headers = *e.headers;
        KeepPartOf(e);
        // The previous worker may still be closing: tried again next frame.
        if(!downloader_->start(req)) return;
    }

    t->state = Transfer::State::Active;
    lane = Lane{};
    lane.item = t;
    lane.started = lane.last_byte = Now();
    if(ready > 0) {
        t->done = t->total = ready;
        SetStage(lane, Stage::WaitingInstall);
    }
}

void TransferQueue::SetStage(Lane &lane, Stage stage) {
    Transfer &t = *lane.item;
    if(t.stage == stage) return;
    t.stage = stage;
    // What was measured belongs to the previous step.
    lane.samples.clear();
    lane.last_byte = Now();
    t.speed = t.peak = t.average = 0;
    t.seconds_left = -1;
    t.stalled = false;
}

void TransferQueue::SetNotices(const TransferRef &t, const std::vector<pinx::install::InstallNotice> &notices) {
    if(t->notices == notices) return;
    t->notices = notices;
    if(!notices.empty()) Tell(t);
}

void TransferQueue::PollInstall(Lane &lane) {
    Transfer &t = *lane.item;
    const auto s = installer_->snapshot();
    SetNotices(lane.item, s.notices);
    t.done  = s.bytes_done;
    t.total = s.bytes_total;
    if((s.state == IState::Done || s.state == IState::Failed) && !s.busy) {
        t.error   = s.error;
        t.problem = s.problem;
        t.kept    = s.kept;
        Finish(lane, s.state == IState::Done ? Transfer::State::Done
                     : t.cancel_requested    ? Transfer::State::Canceled
                                             : Transfer::State::Failed);
        return;
    }
    Measure(lane);
}

void TransferQueue::PollDownload(Lane &lane) {
    Transfer &t = *lane.item;
    if(t.live) { PollLive(lane); return; }
    if(t.stage >= Stage::WaitingInstall) { PollArchive(lane); return; }

    const auto s = downloader_->snapshot();
    t.done  = s.done;
    t.total = s.total;
    if(s.state == DState::Done) {
        // Canceled in the very last moment: the user's word stands.
        if(t.cancel_requested) Finish(lane, Transfer::State::Canceled);
        else if(pinx::install::ArchiveInstaller::Handles(t.entry->filename)) SetStage(lane, Stage::WaitingInstall);
        else {
            std::remove(OriginPath(t.entry->filename).c_str());
            Finish(lane, Transfer::State::Done);
        }
        return;
    }
    if(s.state == DState::Failed || s.state == DState::Canceled) {
        t.error   = s.error;
        t.problem = s.problem;
        struct stat part{};
        t.kept    = stat((kFolder + t.entry->filename + ".part").c_str(), &part) == 0 && part.st_size > 0;
        Finish(lane, s.state == DState::Canceled ? Transfer::State::Canceled : Transfer::State::Failed);
        return;
    }
    if(s.state == DState::Verifying) SetStage(lane, Stage::Verifying);
    if(t.Moving()) Measure(lane);
}

void TransferQueue::PollLive(Lane &lane) {
    Transfer &t = *lane.item;
    const std::string path = kFolder + t.entry->filename;
    const auto s = archives_.snapshot();
    t.done  = s.done;
    t.total = s.total;
    switch(s.state) {
        case AState::Ready:
            // From here on it writes: not with an installation or a removal going on, and
            // before the next package.
            SetStage(lane, Stage::WaitingInstall);
            if(lanes_[0].item || hold_) return;
            SetStage(lane, Stage::Installing);
            archives_.Place();
            return;
        case AState::Done:
            t.processed = true;
            t.where     = s.where;
            Finish(lane, Transfer::State::Done);
            return;
        case AState::Unfit:
            // It goes back to the line, to be saved first.
            archives_.ForgetStream(path);
            if(t.cancel_requested) { Finish(lane, Transfer::State::Canceled); return; }  // it came with the answer
            t.live    = false;
            t.no_live = true;
            t.done = t.total = 0;
            t.state = Transfer::State::Waiting;
            lane = Lane{};
            return;
        case AState::Failed:
            t.error   = s.error;
            t.problem = s.problem;
            if(s.problem == Problem::Damaged) archives_.ForgetStream(path);
            t.kept = pinx::install::ArchiveInstaller::Streamed(path) > 0;
            Finish(lane, Transfer::State::Failed);
            return;
        case AState::Canceled:
            Finish(lane, Transfer::State::Canceled);
            return;
        default: break;
    }
    if(t.stage == Stage::Transferring) Measure(lane);
}

void TransferQueue::PollArchive(Lane &lane) {
    Transfer &t = *lane.item;
    if(t.stage == Stage::WaitingInstall) {
        if(t.cancel_requested) { Finish(lane, Transfer::State::Canceled); return; }
        if(lanes_[0].item || hold_) return;
        pinx::install::ArchiveInstaller::Request req;
        req.path           = kFolder + t.entry->filename;
        req.install_config = ConfigFor(t);
        req.remove_after   = t.remove_after = config_->delete_after_install;
        if(archives_.start(req)) SetStage(lane, Stage::Unpacking);
        return;
    }

    const auto s = archives_.snapshot();
    SetNotices(lane.item, s.notices);
    t.done  = s.done;
    t.total = s.total;
    t.part  = s.part;
    t.parts = s.parts;
    switch(s.state) {
        case AState::Done:
            t.processed = s.installed;
            t.where     = s.where;
            t.warning   = s.warning;
            std::remove(OriginPath(t.entry->filename).c_str());
            Finish(lane, Transfer::State::Done);
            return;
        case AState::Failed:
            t.error   = s.error;
            t.problem = s.problem;
            // A bad file has to be downloaded again; one that did not fit, not.
            if(s.problem == Problem::Damaged || s.problem == Problem::Format) std::remove(OriginPath(t.entry->filename).c_str());
            Finish(lane, Transfer::State::Failed);
            return;
        case AState::Canceled:
            Finish(lane, Transfer::State::Canceled);
            return;
        case AState::Installing: SetStage(lane, Stage::Installing); break;
        case AState::Cleaning:   SetStage(lane, Stage::Cleaning); return;
        default:                 SetStage(lane, Stage::Unpacking); break;
    }
    Measure(lane);
}

// ---- Files on the card ----------------------------------------------------------

std::vector<SavedFile> TransferQueue::SavedFiles() const {
    std::vector<SavedFile> out;
    DIR *dir = opendir(kFolder.c_str());
    if(!dir) return out;
    while(const dirent *d = readdir(dir)) {
        SavedFile f{d->d_name, false, 0};
        struct stat st{};
        if(f.name.ends_with(".live")) {  // what it unpacked is in a folder beside it
            f.partial = true;
            f.name.resize(f.name.size() - 5);
            f.size = pinx::install::ArchiveInstaller::Streamed(kFolder + f.name);
            if(!lanes_[1].item || lanes_[1].item->entry->filename != f.name) out.push_back(std::move(f));
            continue;
        }
        if(f.name.ends_with(".url") || f.name.ends_with(".live.bak") || f.name.ends_with(".live.tmp") || stat((kFolder + f.name).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        f.size = static_cast<std::uint64_t>(st.st_size);
        if(f.name.ends_with(".part")) { f.partial = true; f.name.resize(f.name.size() - 5); }
        if(!lanes_[1].item || lanes_[1].item->entry->filename != f.name) out.push_back(std::move(f));
    }
    closedir(dir);
    std::sort(out.begin(), out.end(), [](const SavedFile &a, const SavedFile &b) { return a.name < b.name; });
    return out;
}

bool TransferQueue::DeleteFile(const std::string &name) {
    if(name.empty() || (lanes_[1].item && lanes_[1].item->entry->filename == name)) return false;
    bool ok = true;
    for(const std::string &path : {kFolder + name, kFolder + name + ".part"}) {
        struct stat st{};
        if(stat(path.c_str(), &st) == 0 && std::remove(path.c_str()) != 0) ok = false;
    }
    if(!ok) return false;
    std::remove(OriginPath(name).c_str());
    archives_.ForgetStream(kFolder + name);
    // It may be downloaded again.
    std::erase_if(items_, [&](const TransferRef &t) {
        return t->state == Transfer::State::Done && !t->Installed() && t->entry->filename == name;
    });
    return true;
}

// ---- Titles of the console ------------------------------------------------------

bool TransferQueue::Installing(std::uint64_t title_id) const {
    return std::any_of(lanes_.begin(), lanes_.end(), [&](const Lane &lane) {
        if(!lane.item || (!lane.item->install && lane.item->stage < Stage::Unpacking)) return false;
        const std::uint64_t id = lane.item->entry->match_id;
        return id == 0 || GameOf(id) == GameOf(title_id);
    });
}

void TransferQueue::Forget(std::uint64_t title_id) {
    std::erase_if(items_, [&](const TransferRef &t) {
        const std::uint64_t id = t->entry->match_id;
        // Without an ID it may be this one, unless it was only a homebrew.
        return t->state == Transfer::State::Done && t->Installed() &&
               (id == 0 ? t->where.empty() : GameOf(id) == GameOf(title_id));
    });
}

void TransferQueue::ForgetHomebrew(const std::string &path) {
    std::erase_if(items_, [&](const TransferRef &t) {
        // "switch": an archive with several apps, which does not say which are its.
        return t->state == Transfer::State::Done && !t->where.empty() && (t->where == "switch" || Fold(path.substr(0, path.find_last_of('/'))) == Fold("sdmc:/" + t->where));
    });
}

void TransferQueue::Finish(Lane &lane, Transfer::State state) {
    const TransferRef t = lane.item;
    t->state = state;
    // Most recent last, so the lists follow the order things ended.
    const auto it = std::find(items_.begin(), items_.end(), t);
    if(it != items_.end()) std::rotate(it, it + 1, items_.end());
    if(state == Transfer::State::Done && t->Installed()) installed_.push_back(t);
    if(state == Transfer::State::Failed) Tell(t);
    tidy_ = tidy_ || t->install;
    lane = Lane{};
    if(state == Transfer::State::Canceled && t->delete_on_cancel) DeleteFile(t->entry->filename);
}

void TransferQueue::Measure(Lane &lane) {
    const double now = Now();
    if(now < lane.next_sample) return;
    lane.next_sample = now + 0.5;

    Transfer &t = *lane.item;
    // Still connecting. Counting from here would take what a resumed download
    // already had on the card for speed.
    if(t.done == 0) {
        lane.samples.clear();
        t.speed        = 0;
        t.seconds_left = -1;
        t.stalled      = now - lane.last_byte > 10.0;
        return;
    }
    if(lane.samples.empty() || t.done < lane.samples.back().bytes) {
        // First sample, or the counter restarted.
        lane.samples.clear();
        lane.first_bytes = t.done;
        lane.started     = lane.last_byte = now;
    } else if(t.done > lane.samples.back().bytes) {
        lane.last_byte = now;
    }
    lane.samples.push_back({now, t.done});
    while(lane.samples.size() > 2 && now - lane.samples.front().t > 5.0) lane.samples.pop_front();

    const double span = now - lane.samples.front().t;
    t.speed   = span > 0 ? static_cast<double>(t.done - lane.samples.front().bytes) / span : 0;
    t.peak    = std::max(t.peak, t.speed);
    const double elapsed = now - lane.started;
    t.average = elapsed > 0 ? static_cast<double>(t.done - lane.first_bytes) / elapsed : 0;
    // With every byte in, the installer still registers the content: not a stall.
    t.stalled = now - lane.last_byte > 10.0 && !(t.total > 0 && t.done >= t.total);
    t.seconds_left = (elapsed >= 3.0 && t.total > t.done && t.speed > 1024)
        ? static_cast<double>(t.total - t.done) / t.speed : -1;
}

}
