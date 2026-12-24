#include <ui/LibraryStore.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>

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

// ApplicationOccupiedSize: one of these for each storage.
struct Occupied { std::uint8_t storage, pad[7]; std::uint64_t app, patch, aoc; };
static_assert(sizeof(Occupied) * 4 == sizeof(NsApplicationOccupiedSize));

#ifdef PNX_TEST_INPUT
// The emulator has no |ns|. Tests list the titles in a file, one per line:
// id|name|publisher|version|bytes on the card|bytes in the console|icon.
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
    // An ID ending in E refuses to start.
    if((title.title_id & 0xF) == 0xE) return MAKERESULT(16, 998);
    std::ofstream("sdmc:/switch/NewBrew/teste_inicio.txt") << "iniciou " << Hex(title.title_id) << "\n";
    return 0;
#else
    const Result rc = appletRequestLaunchApplication(title.title_id, nullptr);
    if(R_SUCCEEDED(rc)) __nx_applet_exit_mode = 1;
    return rc;
#endif
}

void LibraryStore::Reload() {
    if(busy_.load() || worker_.joinable()) again_ = true;
    else Start(nullptr);
}

void LibraryStore::Remove(const EntryRef &title) {
    if(removing_) return;
    // Reading may still be going on: it gives up and starts over afterwards.
    stop_.store(true);
    if(worker_.joinable()) worker_.join();
    removing_ = title;
    Start(title);
}

void LibraryStore::Start(const EntryRef &remove) {
    again_ = false;
    stop_.store(false);
    busy_.store(true);
    worker_ = std::thread([this, remove] {
        if(remove) {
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

void LibraryStore::Stop() {
    stop_.store(true);
    if(worker_.joinable()) worker_.join();
}

void LibraryStore::Read() {
    read_.clear();
    read_rc_ = 0;
    auto add = [this](std::uint64_t id, std::string name, std::string publisher, std::string version, std::uint64_t sd, std::uint64_t nand, std::string icon) {
        auto e = std::make_shared<Entry>();
        e->name      = name.empty() ? Hex(id) : std::move(name);
        e->publisher = std::move(publisher);
        e->version   = std::move(version);
        e->icon_url  = std::move(icon);
        e->title_id  = e->match_id = id;
        e->size      = sd + nand;
        e->source    = Source::Games;
        e->key       = Fold(e->name);
        read_.push_back({std::move(e), sd, nand});
    };

#ifdef PNX_TEST_INPUT
    if(const auto lines = TestLines(); !lines.empty()) {
        svcSleepThread(400000000);
        for(const auto &line : lines) {
            std::string f[7];
            std::istringstream in(line);
            for(auto &s : f) std::getline(in, s, '|');
            add(std::stoull(f[0], nullptr, 16), f[1], f[2], f[3], std::stoull(f[4]), std::stoull(f[5]), f[6]);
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
                if(R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &lang)) && lang) {
                    name      = Bounded(lang->name, sizeof(lang->name));
                    publisher = Bounded(lang->author, sizeof(lang->author));
                }
                version = Bounded(control->nacp.display_version, sizeof(control->nacp.display_version));
            }
            add(id, name, publisher, version, sd, nand, "title:" + Hex(id));
        }
    }
}

void LibraryStore::Tick() {
    if(!worker_.joinable() || busy_.load()) return;
    worker_.join();
    if(removing_) {
        outcome_ = {removing_, remove_rc_};
        removing_.reset();
    }
    if(!stop_.load()) {
        error_ = read_rc_;
        state_ = R_FAILED(read_rc_) ? State::Error : State::Ready;
        // The same list keeps the same entries, and with them the focus.
        const bool same = std::equal(titles_.begin(), titles_.end(), read_.begin(), read_.end(), [](const Title &a, const Title &b) {
            return a.entry->title_id == b.entry->title_id && a.sd == b.sd && a.nand == b.nand && a.entry->version == b.entry->version;
        });
        if(!same) titles_ = std::move(read_);
        ++revision_;
    }
    if(again_) Start(nullptr);
}

bool LibraryStore::TakeOutcome(Outcome &out) {
    if(!outcome_.title) return false;
    out = outcome_;
    outcome_ = {};
    return true;
}

}
