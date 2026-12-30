#include <ui/LibraryStore.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <sys/stat.h>
#include <utility>
#include <unistd.h>
#include <zlib.h>

#include <nlohmann/json.hpp>

#include <app/Erase.hpp>
#include <app/Files.hpp>
#include <app/Nro.hpp>
#include <app/Updater.hpp>
#include <install/ArchiveInstaller.hpp>
#include <install/Forwarders.hpp>

// From libnx. 1: the end of the app closes its process, instead of going back to hbmenu.
extern "C" u32 __nx_applet_exit_mode;

namespace pinx::ui {
namespace {

std::string Hex(std::uint64_t id) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(id));
    return buf;
}

std::string Bounded(const char *s, std::size_t max) { return std::string(s, strnlen(s, max)); }

// Since system 21 the names of a game may come deflated: their size and then the data, in
// the place of the names, and a mark further on. libnx does not know it, and what it gives
// is not text. Described in https://github.com/switchbrew/libnx/issues/714
bool InflateNames(NacpStruct &nacp) {
    constexpr std::size_t kNames = 0x3000, kMark = 0x3215;
    static_assert(sizeof(NacpStruct) == 0x4000);
    auto *raw = reinterpret_cast<std::uint8_t *>(&nacp);
    if(raw[kMark] != 1) return true;
    const std::size_t size = raw[0] | raw[1] << 8;
    if(size == 0 || size > kNames - 2) return false;
    std::vector<std::uint8_t> out(kNames * 2);  // more languages than libnx knows
    z_stream z{};
    if(inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;
    z.next_in   = raw + 2;
    z.avail_in  = static_cast<uInt>(size);
    z.next_out  = out.data();
    z.avail_out = static_cast<uInt>(out.size());
    const int rc = inflate(&z, Z_FINISH);
    const auto made = z.total_out;
    inflateEnd(&z);
    if(rc != Z_STREAM_END || made < kNames) return false;
    std::memcpy(raw, out.data(), kNames);
    raw[kMark] = 0;
    return true;
}

std::optional<std::uint32_t> InstalledNumber(std::uint64_t id) {
    std::optional<std::uint32_t> out;
    NsApplicationContentMetaStatus metas[32];
    for(s32 at = 0, n = 0; R_SUCCEEDED(nsListApplicationContentMetaStatus(id, at, metas, 32, &n)) && n > 0; at += n) {
        for(s32 i = 0; i < n; ++i) {
            const auto &m = metas[i];
            if((m.meta_type == NcmContentMetaType_Application || m.meta_type == NcmContentMetaType_Patch) && m.storageID != NcmStorageId_None)
                out = std::max(out.value_or(0), static_cast<std::uint32_t>(m.version));
        }
    }
    return out;
}

// ApplicationOccupiedSize: one of these for each storage.
struct Occupied { std::uint8_t storage, pad[7]; std::uint64_t app, patch, aoc; };
static_assert(sizeof(Occupied) * 4 == sizeof(NsApplicationOccupiedSize));

const std::string kCard    = "sdmc:/";
const std::string kSwitch  = "sdmc:/switch";
const std::string kOrigins = "sdmc:/switch/NewBrew/installed.json";

std::string ParentOf(const std::string &path) { return path.substr(0, path.find_last_of('/')); }

// The .nro files right inside |folder|, and its folders when they are wanted. Nothing
// of the system nor of this app.
std::vector<std::string> NrosIn(const std::string &folder, std::vector<std::string> *folders = nullptr) {
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    std::error_code ec;
    for(fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string(), path = folder + "/" + name, low = Fold(name);
        std::error_code no;
        if(low.ends_with(".nro")) {
            if(!pinx::install::ProtectedPath(path.substr(kCard.size())) && it->is_regular_file(no)) out.push_back(path);
        } else if(folders && !pinx::install::ProtectedPath(path.substr(kCard.size()) + "/") && it->is_directory(no)) {
            folders->push_back(path);
        }
    }
    return out;
}

// How many .nro there are in |folder|, at any depth; -1 when it cannot be read.
int CountNros(const std::string &folder) {
    int n = 0;
    std::error_code ec;
    for(std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if(Fold(it->path().filename().string()).ends_with(".nro")) ++n;
    return ec ? -1 : n;
}

// |left|: the .nro is gone, but its folder is not.
Result RemoveHomebrew(const std::string &path, const std::string &folder, bool &left) {
    constexpr Result kRefused = LibraryStore::kRefused;
    const auto allowed = [](const std::string &p) {
        return p.starts_with(kSwitch + "/") && p.size() > kSwitch.size() + 1 && pinx::install::SafePath(p.substr(kCard.size())) &&
               !pinx::install::ProtectedPath(p.substr(kCard.size())) && !pinx::install::ProtectedPath(p.substr(kCard.size()) + "/");
    };
    if(!allowed(path)) return kRefused;
    // Another app may be deeper in it, or have come since the list was read.
    if(!folder.empty() && (!allowed(folder) || ParentOf(folder) != kSwitch || ParentOf(path) != folder || CountNros(folder) != 1)) return kRefused;
    // The app first: when it cannot be erased, its files stay with it.
    const Result rc = pinx::app::EraseFile(path);
    if(R_FAILED(rc)) return rc;
    if(!folder.empty()) {
        const Result rest = pinx::app::EraseFolder(folder);
        left = R_FAILED(rest);
        return rest;
    }
    if(ParentOf(path) != kSwitch) rmdir(ParentOf(path).c_str());  // only when empty
    return 0;
}

// Of a homebrew, the folder: what is right in "switch" is only known by its own path.
std::string OriginKey(const Entry &e) {
    return IsHomebrew(e) ? Fold(ParentOf(e.url).substr(kCard.size())) : Hex(GameOf(e.title_id));
}

#ifdef PNX_TEST_INPUT
// The emulator has no |ns|. Tests list the titles in a file, one per line:
// id|name|publisher|version|bytes on the card|bytes in the console|icon|number of the version.
// An ID ending in F refuses to be removed.
constexpr const char *kTestTitles = "sdmc:/switch/NewBrew/teste_titulos.txt";

std::vector<std::string> TestLines() {
    std::vector<std::string> out;
    std::ifstream in(kTestTitles);
    for(std::string line; std::getline(in, line);) if(!line.empty()) out.push_back(line);
    return out;
}
#endif

}

bool LibraryStore::IsRunning(const Entry &title) {
    u64 id = 0;
    return R_SUCCEEDED(svcGetInfo(&id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)) && id == title.title_id;
}

Result LibraryStore::Launch(const Entry &title) {
#ifdef PNX_TEST_INPUT
    if(IsHomebrew(title)) {
        std::ofstream("sdmc:/switch/NewBrew/teste_inicio.txt") << "iniciou " << title.url << "\n";
        return 0;
    }
    // An ID ending in E refuses to start.
    if((title.title_id & 0xF) == 0xE) return MAKERESULT(16, 998);
    std::ofstream("sdmc:/switch/NewBrew/teste_inicio.txt") << "iniciou " << Hex(title.title_id) << "\n";
    return 0;
#else
    if(IsHomebrew(title)) {
        // Opened when this app ends, in the place of hbmenu.
        if(!envHasNextLoad()) return MAKERESULT(Module_Libnx, LibnxError_NotFound);
        return envSetNextLoad(title.url.c_str(), ("\"" + title.url + "\"").c_str());
    }
    const Result rc = appletRequestLaunchApplication(title.title_id, nullptr);
    if(R_SUCCEEDED(rc)) __nx_applet_exit_mode = 1;
    return rc;
#endif
}

void LibraryStore::Reload() {
    if(busy_.load() || worker_.joinable()) again_ = true;
    else Start(nullptr);
}

void LibraryStore::MakeShortcut(const EntryRef &nro, bool nand) {
    if(Writing()) return;
    stop_.store(true);
    if(worker_.joinable()) worker_.join();
    linking_      = nro;
    link_to_nand_ = nand;
    linked_       = {};
    Start(nullptr);
}

void LibraryStore::Remove(const EntryRef &title, const std::string &folder) {
    if(Writing()) return;
    // Reading may still be going on: it gives up and starts over afterwards.
    stop_.store(true);
    if(worker_.joinable()) worker_.join();
    removing_ = title;
    Start(title, folder);
}

void LibraryStore::Start(const EntryRef &remove, const std::string &folder) {
    again_ = false;
    stop_.store(false);
    busy_.store(true);
    folder_left_ = shortcut_running_ = false;
    shortcuts_.clear();
    shortcut_rc_ = 0;
    worker_ = std::thread([this, remove, folder] {
        if(remove && IsHomebrew(*remove)) {
            remove_rc_ = RemoveHomebrew(remove->url, folder, folder_left_);
            if(R_SUCCEEDED(remove_rc_) || folder_left_) RemoveShortcuts(remove->url);
        } else if(linking_) {
            const std::string self = pinx::app::Updater::KnowsSelf() ? pinx::app::Updater::Target() : "";
            const auto where = link_to_nand_ ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
            if(!pinx::install::ForwardersOf(linking_->url).empty()) linked_.made = Made::There;
            else if(!pinx::install::MakeForwarder(linking_->url, where, self, linked_.error)) linked_.made = Made::Failed;
        } else if(remove) {
#ifdef PNX_TEST_INPUT
            const auto lines = TestLines();
            const std::string id = Hex(remove->title_id);
            svcSleepThread(1500000000);
            remove_rc_ = id.back() == 'F' ? MAKERESULT(16, 999) : 0;
            if(R_SUCCEEDED(remove_rc_)) {
                std::ofstream out(kTestTitles, std::ios::trunc);
                for(const auto &l : lines) if(l.compare(0, 16, id) != 0) out << l << "\n";
            }
#else
            remove_rc_ = nsDeleteApplicationCompletely(remove->title_id);
#endif
        }
        Read();
        busy_.store(false);
    });
}

// They would open nothing.
void LibraryStore::RemoveShortcuts(const std::string &nro) {
    for(const std::uint64_t id : pinx::install::ForwardersOf(nro)) {
        Entry title;
        title.title_id = id;
        // hbmenu, or another app that opens homebrew, may have come from one of them.
        if(IsRunning(title)) { shortcut_running_ = true; continue; }
        const Result rc = pinx::install::RemoveForwarder(id);
        if(R_SUCCEEDED(rc)) shortcuts_.push_back(id); else shortcut_rc_ = rc;
    }
}

void LibraryStore::Stop() {
    stop_.store(true);
    if(worker_.joinable()) worker_.join();
}

void LibraryStore::Read() {
    read_.clear();
    read_rc_ = 0;
    ReadTitles();
    if(!stop_.load()) ReadHomebrew();
}

// As hbmenu does: sdmc:/switch and one folder down.
void LibraryStore::ReadHomebrew() {
    std::vector<std::string> folders, files = NrosIn(kSwitch, &folders);
    const std::string self = pinx::app::Updater::KnowsSelf() ? Fold(pinx::app::Updater::Target()) : "";
    const auto add = [&](const std::string &path, const std::string &folder) {
        pinx::app::NroInfo info;
        struct stat st{};
        if(Fold(path) == self || !pinx::app::ReadNro(path, info) || stat(path.c_str(), &st) != 0) return;
        const std::string file = path.substr(path.find_last_of('/') + 1);
        auto e = std::make_shared<Entry>();
        e->name      = info.name.empty() ? file.substr(0, file.size() - 4) : info.name;
        e->publisher = info.author;
        e->version   = info.version;
        e->url       = path;
        e->format    = "nro";
        e->icon_url  = info.icon ? "nro:" + path : "";
        e->size      = static_cast<std::uint64_t>(st.st_size);
        e->source    = Source::Homebrew;
        e->key       = Fold(e->name);
        e->hay       = Fold(e->publisher);
        const std::uint64_t size = e->size;
        read_.push_back({std::move(e), size, 0, st.st_mtime > 0 ? static_cast<std::uint64_t>(st.st_mtime) : 0, folder, std::nullopt});
    };
    for(const auto &f : files) if(!stop_.load()) add(f, "");
    for(const auto &folder : folders) {
        if(stop_.load()) return;
        const auto inside = NrosIn(folder);
        for(const auto &f : inside) add(f, inside.size() == 1 ? folder : "");
    }
}

void LibraryStore::ReadTitles() {
    auto add = [this](std::uint64_t id, std::string name, std::string publisher, std::string version, std::uint64_t sd, std::uint64_t nand, std::string icon, std::uint64_t when, std::optional<std::uint32_t> number) {
        auto e = std::make_shared<Entry>();
        e->name      = name.empty() ? Hex(id) : std::move(name);
        e->publisher = std::move(publisher);
        e->version   = std::move(version);
        e->icon_url  = std::move(icon);
        e->title_id  = e->match_id = id;
        e->size      = sd + nand;
        e->source    = Source::Games;
        e->key       = Fold(e->name);
        e->hay       = Fold(e->publisher);
        FillScore(*e, id);
        read_.push_back({std::move(e), sd, nand, when, "", number});
    };

#ifdef PNX_TEST_INPUT
    if(const auto lines = TestLines(); !lines.empty()) {
        svcSleepThread(400000000);
        for(const auto &line : lines) {
            std::string f[8];
            std::istringstream in(line);
            for(auto &s : f) std::getline(in, s, '|');
            add(std::stoull(f[0], nullptr, 16), f[1], f[2], f[3], std::stoull(f[4]), std::stoull(f[5]), f[6], 0,
                f[7].empty() ? std::nullopt : std::optional<std::uint32_t>(static_cast<std::uint32_t>(std::stoul(f[7]))));
        }
        return;
    }
#endif

    const auto control = std::make_unique<NsApplicationControlData>();
    NsApplicationRecord records[32];
    for(s32 offset = 0;;) {
        s32 n = 0;
        read_rc_ = nsListApplicationRecord(records, 32, offset, &n);
        if(R_FAILED(read_rc_) || n <= 0) break;
        offset += n;
        for(s32 i = 0; i < n; ++i) {
            if(stop_.load()) return;
            const u64 id = records[i].application_id;
            std::uint64_t sd = 0, nand = 0;
            NsApplicationOccupiedSize raw{};
            if(R_SUCCEEDED(nsCalculateApplicationOccupiedSize(id, &raw))) {
                Occupied per[4];
                std::memcpy(per, &raw, sizeof(per));
                for(const auto &o : per) {
                    if(o.storage == NcmStorageId_SdCard) sd += o.app + o.patch + o.aoc;
                    else if(o.storage == NcmStorageId_BuiltInUser) nand += o.app + o.patch + o.aoc;
                }
                // Archived, or only in a game card: nothing here to remove.
                if(sd + nand == 0) continue;
            }
            std::string name, publisher, version;
            u64 actual = 0;
            if(R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(*control), &actual)) && actual >= sizeof(control->nacp)) {
                NacpLanguageEntry *lang = nullptr;
                if(InflateNames(control->nacp) && R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &lang)) && lang) {
                    name      = Bounded(lang->name, sizeof(lang->name));
                    publisher = Bounded(lang->author, sizeof(lang->author));
                }
                version = Bounded(control->nacp.display_version, sizeof(control->nacp.display_version));
            }
            add(id, name, publisher, version, sd, nand, "title:" + Hex(id), records[i].last_updated, InstalledNumber(id));
        }
    }
    // The unit of |last_updated| is not documented. When it does not look like seconds,
    // only their order is kept, in numbers below any date.
    const auto seconds = [](const Title &t) { return t.when == 0 || (t.when > 1400000000ULL && t.when < 4000000000ULL); };
    if(std::all_of(read_.begin(), read_.end(), seconds)) return;
    std::vector<std::uint64_t> all;
    for(const auto &t : read_) all.push_back(t.when);
    std::sort(all.begin(), all.end());
    for(auto &t : read_) if(t.when) t.when = static_cast<std::uint64_t>(std::lower_bound(all.begin(), all.end(), t.when) - all.begin()) + 1;
}

void LibraryStore::Tick() {
    if(!worker_.joinable() || busy_.load()) return;
    worker_.join();
    if(removing_) {
        outcome_ = {removing_, remove_rc_, folder_left_, shortcuts_, shortcut_rc_, shortcut_running_};
        // Another app may still be in the same folder.
        const std::string key = OriginKey(*removing_);
        const bool last = std::none_of(read_.begin(), read_.end(), [&](const Title &t) { return OriginKey(*t.entry) == key; });
        if(R_SUCCEEDED(remove_rc_) || folder_left_) {
            LoadOrigins();
            if(origins_.erase(KeyOf(*removing_)) + (last ? origins_.erase(key) : 0)) SaveOrigins();
        }
        std::size_t gone = 0;
        for(const auto id : shortcuts_) gone += origins_.erase(Hex(GameOf(id)));
        if(gone) SaveOrigins();
        removing_.reset();
    }
    if(linking_) linked_.title = std::exchange(linking_, nullptr);
    if(!stop_.load()) {
        error_ = read_rc_;
        state_ = R_FAILED(read_rc_) && read_.empty() ? State::Error : State::Ready;
        // The same list keeps the same entries, and with them the focus.
        const bool same = std::equal(titles_.begin(), titles_.end(), read_.begin(), read_.end(), [](const Title &a, const Title &b) {
            return SameTitle(*a.entry, *b.entry) && a.sd == b.sd && a.nand == b.nand && a.when == b.when && a.folder == b.folder && a.entry->version == b.entry->version && a.number == b.number;
        });
        if(!same) titles_ = std::move(read_);
        ++revision_;
    }
    if(again_) Start(nullptr);
}

// ---- Where each one came from -----------------------------------------------------

void LibraryStore::LoadOrigins() {
    if(origins_read_) return;
    origins_read_ = true;
    const auto all = nlohmann::json::parse(pinx::app::ReadWhole(kOrigins), nullptr, false);
    if(!all.is_object()) return;
    for(const auto &[key, o] : all.items()) {
        try {
            if(const auto s = ParseSource(o.at("source").get<std::string>()))
                origins_[key] = {*s, o.value("when", std::uint64_t{0}), o.value("url", ""), o.value("catalog", ""), o.value("name", ""), o.value("version", "")};
        }
        catch(const std::exception &) {}  // written by hand
    }
}

void LibraryStore::SaveOrigins() const {
    auto all = nlohmann::json::object();
    for(const auto &[key, o] : origins_) {
        all[key] = {{"source", SourceKey(o.source)}, {"when", o.when}};
        if(!o.url.empty()) all[key].update({{"url", o.url}, {"catalog", o.catalog}, {"name", o.name}, {"version", o.version}});
    }
    pinx::app::WriteWhole(kOrigins, all.dump(1, ' ', false, nlohmann::json::error_handler_t::replace));
}

const LibraryStore::Origin *LibraryStore::OriginOf(const Entry &title) {
    LoadOrigins();
    auto it = origins_.find(KeyOf(title));
    if(it == origins_.end()) it = origins_.find(OriginKey(title));
    return it == origins_.end() ? nullptr : &it->second;
}

void TitleKinds::Add(Source s, const std::vector<EntryRef> &items) {
    for(const auto &e : items) {
        if(e->match_id) known_.emplace(GameOf(e->match_id), s);
        for(const auto &o : e->options) if(o->match_id) known_.emplace(GameOf(o->match_id), s);
    }
}

// What this app installed is known; then comes the tab whose catalog has it; last, the ID:
// those of the eShop begin with 01, and the ones made up for ports usually do not.
Source TitleKinds::Of(LibraryStore &library, const Entry &e) const {
    if(const auto *o = library.OriginOf(e)) return o->source;
    if(IsHomebrew(e)) return Source::Homebrew;
    if(const auto it = known_.find(GameOf(e.title_id)); it != known_.end()) return it->second;
    return e.title_id >> 56 == 1 ? Source::Games : Source::Ports;
}

std::string LibraryStore::KeyOf(const Entry &title) {
    return IsHomebrew(title) ? Fold(title.url.substr(kCard.size())) : OriginKey(title);
}

void LibraryStore::Remember(const Entry &item, const std::string &where) {
    // Not known: an archive with several apps, and a package without an ID. One archive
    // may bring both a homebrew and the package that opens it.
    std::vector<std::string> keys;
    if(!where.empty() && where != "switch") keys.push_back(Fold(where));
    if(item.match_id) keys.push_back(Hex(GameOf(item.match_id)));
    // Not when there is only a package in it.
    if(!where.empty() && !item.binary.empty()) keys.push_back(item.binary);
    if(keys.empty()) return;
    LoadOrigins();
    const auto now = static_cast<std::uint64_t>(std::max<std::time_t>(0, std::time(nullptr)));
    // A DLC is not the game: what is known about that stays.
    const bool addon = IsDlc(item.match_id);
    for(const auto &key : keys) {
        auto &o = origins_[key];
        o.source = item.source;
        o.when   = now;
        if(addon) continue;
        o.url     = item.url;
        o.catalog = item.catalog;
        o.name    = item.key;
        o.version = item.version;
    }
    SaveOrigins();
}

bool LibraryStore::TakeShortcut(Shortcut &out) {
    if(!linked_.title) return false;
    out = std::exchange(linked_, {});
    return true;
}

bool LibraryStore::TakeOutcome(Outcome &out) {
    if(!outcome_.title) return false;
    out = outcome_;
    outcome_ = {};
    return true;
}

}
