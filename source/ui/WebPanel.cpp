#include <ui/WebPanel.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <iterator>
#include <set>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <nlohmann/json.hpp>
#include <switch.h>

#include <app/Files.hpp>
#include <app/I18n.hpp>
#include <app/Updater.hpp>
#include <download/FsGuard.hpp>
#include <install/NcmWrapper.hpp>
#include <net/HttpClient.hpp>
#include <ui/BrowseTab.hpp>
#include <ui/DetailsTab.hpp>
#include <ui/SettingsTab.hpp>
#include <ui/UpdatePanel.hpp>
#include <ui/UpdateStore.hpp>

namespace pinx::ui {

using pinx::i18n::tr;
using pinx::i18n::trf;
using json = nlohmann::json;

namespace {

using WebResponse = pinx::net::WebResponse;
using Updater     = pinx::app::Updater;

constexpr std::size_t   kPage   = 60;                 // items at a time
constexpr std::uint64_t kMaxNro = 256ull << 20;
constexpr std::uint64_t kMaxRefused = 64ull << 20;
constexpr std::uint64_t kMaxLog = 256 * 1024;
constexpr int           kTries  = 5;                  // wrong PINs before it has to wait

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

WebResponse Json(const json &j, int status = 200) { return {status, j.dump(-1, ' ', false, json::error_handler_t::replace)}; }
WebResponse Fail(int status, const char *why) { return Json({{"error", why}}, status); }

// The address of an item may carry what the store asks for: the browser only gets this.
std::string IdOf(const std::string &text) {
    std::uint64_t h = 0xCBF29CE484222325;
    for(const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001B3;
    char out[20];
    std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(h));
    return out;
}

const std::string &UrlOf(const Entry &e) { return e.url.empty() && !e.options.empty() ? e.options.front()->url : e.url; }
// A game may have only its updates in the stores.
std::string IdOf(const Entry &e) { const auto &url = UrlOf(e); return IdOf(url.empty() ? "\n" + std::to_string(e.match_id) + e.key : url); }

std::string TitleId(const Entry &e) {
    if(!e.match_id) return "";
    char out[20];
    std::snprintf(out, sizeof(out), "%016llX", static_cast<unsigned long long>(GameOf(e.match_id)));
    return out;
}

const char *ToneName(Said::Tone t) { return t == Said::Tone::Good ? "good" : t == Said::Tone::Warn ? "warn" : t == Said::Tone::Bad ? "bad" : ""; }
json SaidJson(const Said &s) { return {{"text", s.text}, {"tone", ToneName(s.tone)}}; }

const char *StateName(const TransferRef &t) {
    if(!t) return "";
    switch(t->state) {
        case Transfer::State::Waiting: return "waiting";
        case Transfer::State::Active:  return "active";
        case Transfer::State::Done:    return "done";
        case Transfer::State::Failed:  return "failed";
        case Transfer::State::Canceled: return "canceled";
        default:                       return "";
    }
}

// What a page sends.
struct Asked {
    json j;
    explicit Asked(const std::string &body) : j(json::parse(body, nullptr, false)) {}
    bool        Has(const char *key) const { return j.is_object() && j.contains(key); }
    std::string Text(const char *key) const { return Has(key) && j[key].is_string() ? j[key].get<std::string>() : ""; }
    bool        On(const char *key) const { return Has(key) && j[key] == true; }
};

template <class List>
auto FindStore(List &list, const std::string &id) { return std::find_if(list.begin(), list.end(), [&](const auto &c) { return IdOf(c.url) == id; }); }

// The form of a store, as the page sends it. |old|: the one it changes, or nullptr. The page never
// gets the password: when it sends none, the one of |old| stays, but only for the same server.
const char *ReadStore(const Asked &j, const pinx::app::CatalogSource *old, pinx::app::CatalogSource &out, pinx::app::StoreAddress &a) {
    const char *why = nullptr;
    const auto text = [&](const char *key, std::size_t most) {
        std::string s = j.Text(key);
        std::erase_if(s, [](unsigned char c) { return c < 0x20 || c == 0x7F; });
        if(s.size() > most) why = "long";
        return s;
    };
    const auto word = [&](const char *key, std::size_t most) {
        std::string s = text(key, most);
        s.erase(0, s.find_first_not_of(' '));
        s.resize(s.find_last_not_of(' ') + 1);
        return s;
    };
    out.name     = word("name", 160);
    out.username = word("user", 400);
    out.enabled  = j.On("on");
    a = {word("protocol", 10), "", word("port", 10), "/"};
    const std::string host = word("host", 2000), path = word("path", 2000);
    if(why) return why;
    if(!a.port.empty() && !pinx::app::ValidPort(a.port)) return "settings.bad_port";
    pinx::app::CatalogSource login;  // of an address that brings one
    const bool whole = path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0;
    if(!whole && !path.empty()) a.path = path.front() == '/' ? path : "/" + path;
    if((why = pinx::app::TypeAddress(a, login, whole ? path : host))) return why;
    out.url = pinx::app::JoinAddress(a);

    if(!login.username.empty() || !login.password.empty()) {
        out.username = login.username;
        out.password = login.password;
    } else if(j.Has("password")) {
        out.password = text("password", 400);
    } else if(old && !old->password.empty() && (!out.username.empty() || old->username.empty())) {
        const auto server = [](const pinx::app::StoreAddress &s) {
            std::string at = pinx::app::JoinAddress({s.protocol, s.host, s.port, "/"});
            for(char &c : at) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return at;
        };
        if(server(a) != server(pinx::app::SplitAddress(old->url))) return "password";
        out.password = old->password;
    }
    return why;
}

// "a|b": what was marked in the filters. The last one may be empty, which is one of them.
std::set<std::string> Marked(const pinx::net::WebRequest &r, const char *name) {
    std::set<std::string> out;
    if(!r.query.contains(name)) return out;
    const std::string text = r.Query(name);
    for(std::size_t i = 0, end; i <= text.size(); i = end + 1) {
        end = std::min(text.find('|', i), text.size());
        out.insert(text.substr(i, end - i));
    }
    return out;
}

bool Has(const std::vector<std::string> &list, const std::string &v) { return std::find(list.begin(), list.end(), v) != list.end(); }

bool SameText(const std::string &a, const std::string &b) {
    unsigned char diff = a.size() != b.size() || a.empty();
    for(std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

std::string Dotted(std::uint32_t ip) {
    in_addr a{};
    a.s_addr = ip;
    char out[INET_ADDRSTRLEN] = {};
    return inet_ntop(AF_INET, &a, out, sizeof(out)) ? out : "";
}

}

// ---- From the interface ---------------------------------------------------------

void WebPanel::NewPin() {
    // The seed of the process may repeat from one opening to the next (it does in the emulator):
    // the console's own generator goes over it, and the clock too in case that one does not answer.
    u64 mine[3], system[3] = {};
    randomGet(mine, sizeof(mine));
    if(R_SUCCEEDED(csrngInitialize())) {
        if(R_FAILED(csrngGetRandomBytes(system, sizeof(system)))) std::fill(std::begin(system), std::end(system), 0);
        csrngExit();
    }
    for(int i = 0; i < 3; ++i) mine[i] ^= system[i] ^ armGetSystemTick();
    char pin[8], key[33];
    std::snprintf(pin, sizeof(pin), "%06u", static_cast<unsigned>(mine[0] % 1000000));
    std::snprintf(key, sizeof(key), "%016llx%016llx", static_cast<unsigned long long>(mine[1]), static_cast<unsigned long long>(mine[2]));
    sv_.config->web_pin = pin;
    sv_.config->web_key = key;
}

void WebPanel::Follow() {
    const auto &cfg = *sv_.config;
    if(!cfg.web) { Stop(); view_ = {}; return; }
    if(cfg.web_pin.size() != 6 || cfg.web_key.size() != 32) { NewPin(); cfg.Save(); }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        pin_      = cfg.web_pin;
        key_      = cfg.web_key;
        language_ = cfg.language;
    }
    if(!server_.Running()) {
        {
            std::lock_guard<std::mutex> lk(tasks_mtx_);
            leaving_ = false;
        }
        server_.Start({[this](const Request &r) { return Answer(r); }, [this](const Request &r) { return Receive(r); }});
        view_.state = View::State::Starting;
    }
    frames_ = 0;
}

void WebPanel::Stop() {
    {
        std::lock_guard<std::mutex> lk(tasks_mtx_);
        leaving_ = true;
    }
    tasks_cv_.notify_all();
    server_.Stop();
    lookup_.reset();  // after the thread that uses it
    // The lists would keep the entries of the stores in memory with nobody to see them.
    shelves_ = {};
    showcase_.reset();
    kinds_.Clear();
    icons_.clear();
}

void WebPanel::Tick() {
    if(!server_.Running()) return;
    {
        std::lock_guard<std::mutex> lk(tasks_mtx_);
        for(Task *t : tasks_) { t->run(); t->done = true; }
        if(!tasks_.empty()) { tasks_.clear(); tasks_cv_.notify_all(); }
    }
    if(frames_++ % 30 != 0) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        language_ = sv_.config->language;
    }
    View now;
    now.pin = sv_.config->web_pin;
    if(server_.Address() == 0) now.state = View::State::NoNetwork;
    else if(server_.Port() == 0) now.state = View::State::Starting;
    else {
        now.state   = View::State::On;
        now.address = "http://" + Dotted(server_.Address()) + ":" + std::to_string(server_.Port());
    }
    if(now.state == view_.state && now.address == view_.address && now.pin == view_.pin) return;
    // After "#" it stays in the browser: it is not in what goes through the network.
    if(now.state == View::State::On) now.code = pinx::app::MakeQrCode(now.address + "/#" + now.pin);
    view_ = std::move(now);
}

bool WebPanel::Used() const { return server_.Running() && Now() - used_.load() < 10; }

WebPanel::Leave WebPanel::TakeRestart() {
    if(restart_at_ == 0 || Now() < restart_at_) return Leave::No;
    restart_at_ = 0;
    restarting_.store(false);
    return restart_to_;
}

EntryRef WebPanel::TakeLaunch() { return launch_ && Now() >= launch_at_ ? std::exchange(launch_, nullptr) : nullptr; }

// ---- From the server ------------------------------------------------------------

bool WebPanel::OnUi(std::function<void()> run) {
    Task task{std::move(run)};
    std::unique_lock<std::mutex> lk(tasks_mtx_);
    if(leaving_) return false;
    tasks_.push_back(&task);
    // With the console on the HOME menu, or while the keyboard is open, nobody answers.
    // Who comes next does not wait as long, or the others would be left without an answer.
    tasks_cv_.wait_for(lk, std::chrono::milliseconds(deaf_ ? 300 : 3000), [&] { return task.done || leaving_; });
    if(!task.done) tasks_.remove(&task);
    deaf_ = !task.done;
    return task.done;
}

bool WebPanel::Trusted(const Request &r) {
    std::string host = r.Header("host");
    host.resize(std::min(host.find(':'), host.size()));
    return !host.empty() && host.find_first_not_of("0123456789.") == std::string::npos;
}

bool WebPanel::Inside(const Request &r) {
    std::lock_guard<std::mutex> lk(mtx_);
    return SameText(r.Cookie("newbrew"), key_);
}

WebPanel::Response WebPanel::Answer(const Request &r) {
    // A site that points its own name to the console could speak in the place of the user.
    if(!Trusted(r)) return Fail(403, "host");
    if(r.method == "GET" || r.method == "HEAD") {
        static constexpr struct { const char *path, *file, *type; } kFiles[] = {
            {"/", "index.html", "text/html; charset=utf-8"}, {"/app.js", "app.js", "text/javascript; charset=utf-8"},
            {"/app.css", "app.css", "text/css; charset=utf-8"}, {"/icon.png", "icon.png", "image/png"}, {"/icons.png", "../ui_icons.png", "image/png"}};
        for(const auto &f : kFiles) if(r.path == f.path)
            return {200, pinx::app::ReadWhole(std::string("romfs:/web/") + f.file), f.type,
                    {"Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self' https: http:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"}};
        if(r.path == "/api/texts") return Texts();
    }
    // A page of somewhere else cannot send this header without asking first, and nobody answers.
    else if(r.method != "POST" || r.Header("x-newbrew") != "1") return Fail(403, "header");
    else if(r.path == "/api/login") return Login(r);

    if(r.path.rfind("/api/", 0) != 0) return Fail(404, "path");
    if(!Inside(r)) return Fail(401, "login");
    used_.store(Now());
    if(r.method != "POST") {
        if(r.path == "/api/state") return State();
        if(r.path == "/api/items") return Items(r);
        if(r.path == "/api/item")  return Item(r);
        if(r.path == "/api/log")   return Log(r);
        if(r.path == "/api/discover") return Discover(r);
        if(r.path == "/api/filters")  return Filters(r);
        if(r.path == "/api/search")   return Search(r);
        if(r.path == "/api/library")  return Library();
        if(r.path == "/api/icon")     return Icon(r);
        if(r.path == "/api/updates")  return Updates();
        if(r.path == "/api/files")    return Files();
        if(r.path == "/api/settings") return Settings();
        if(r.path == "/api/version")   return Version();
        if(r.path == "/api/store")     return Store(r);
        if(r.path == "/api/store/try") return StoreTry(r);
    } else {
        if(r.path == "/api/add")     return Add(r);
        if(r.path == "/api/queue")   return Queue(r);
        if(r.path == "/api/restart") return Restart(r);
        if(r.path == "/api/library")  return DoLibrary(r);
        if(r.path == "/api/updates")  return DoUpdates(r);
        if(r.path == "/api/files")    return DoFile(r);
        if(r.path == "/api/settings") return DoSettings(r);
        if(r.path == "/api/store")    return DoStore(r);
        if(r.path == "/api/version")  return DoVersion(r);
    }
    return Fail(404, "path");
}

WebPanel::Response WebPanel::Login(const Request &r) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if(locked_for_ != key_) { locked_for_ = key_; wrong_ = 0; locked_until_ = 0; }
    }
    if(const double wait = locked_until_ - Now(); wait > 0) return Json({{"error", "locked"}, {"seconds", static_cast<int>(wait) + 1}}, 429);
    const std::string pin = Asked(r.body).Text("pin");
    std::string key;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if(SameText(pin, pin_)) key = key_;
    }
    if(key.empty()) {
        // Each wrong one after the first few costs twice as much as the one before.
        if(++wrong_ >= kTries) locked_until_ = Now() + std::min(900, 30 << std::min(wrong_ - kTries, 5));
        return Fail(401, "pin");
    }
    wrong_ = 0;
    return {204, "", "", {"Set-Cookie: newbrew=" + key + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=31536000"}};
}

WebPanel::Response WebPanel::Texts() {
    std::string language;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        language = language_;
    }
    json out = json::object();
    for(const std::string &l : {std::string("en-US"), language}) {
        const auto j = json::parse(pinx::app::ReadWhole("romfs:/i18n/" + l + "/portnx.json"), nullptr, false);
        // The page says the same as the app: "nav.games", "web.enter".
        if(j.is_object()) for(const auto &[section, texts] : j.items()) if(texts.is_object()) for(const auto &[key, text] : texts.items()) out[section + "." + key] = text;
    }
    out["lang"] = language;
    return Json(out);
}

json WebPanel::Moving(const TransferRef &ref) {
    const Transfer &t = *ref;
    const Entry &e = *t.entry;
    const bool active = t.state == Transfer::State::Active;
    const auto steps = t.Steps();
    const auto now = std::find(steps.begin(), steps.end(), t.Current());
    json out = {{"id", IdOf(e.url)}, {"name", e.name}, {"icon", Picture(e)}, {"title", TitleId(e)}, {"kind", SourceKey(e.source)}, {"format", e.format}, {"file", e.filename}, {"state", StateName(ref)},
                {"percent", t.Percent()}, {"said", SaidJson(active ? StatusOf(t) : DetailOf(t))}, {"direct", t.install}, {"size", e.size}};
    if(!active && t.state != Transfer::State::Done) {
        if(t.state == Transfer::State::Failed) out["help"] = JoinDot({ProblemText(t.problem) + ". " + ProblemHelp(t.problem) + (t.GoesOn() ? " " + tr("problem.goes_on_help") : ""), t.error.empty() ? "" : trf("problem.detail", {t.error})});
        return out;
    }
    out["steps"] = StepNames(t);
    out["step"]  = active ? now - steps.begin() : static_cast<std::ptrdiff_t>(steps.size());
    if(!active) return out;
    out.update({{"done", t.done}, {"total", t.total}, {"speed", std::max(t.speed, 0.0)}, {"left", t.seconds_left}, {"peak", std::max(t.peak, 0.0)}, {"average", std::max(t.average, 0.0)}, {"canceling", t.cancel_requested},
                {"moves", !(t.stalled && t.Moving())}});
    return out;
}

const SpaceInfo &WebPanel::Space(bool nand) {
    if(Now() - space_at_ > 5) { space_at_ = Now(); for(const bool n : {false, true}) space_[n] = ReadSpace(n); }
    return space_[nand];
}

WebPanel::Response WebPanel::State() {
    json out;
    const bool ok = OnUi([&] {
        json queue = json::array();
        for(const auto &t : sv_.queue->Active()) queue.push_back(Moving(t));
        for(const auto &t : sv_.queue->Waiting()) queue.push_back(Moving(t));
        // The latest first, as in the app.
        const auto add = [&](const std::vector<TransferRef> &list) { for(auto t = list.rbegin(); t != list.rend(); ++t) queue.push_back(Moving(*t)); };
        add(sv_.queue->With({Transfer::State::Failed, Transfer::State::Canceled}));
        add(sv_.queue->With({Transfer::State::Done}));
        out["queue"]   = std::move(queue);
        out["pending"] = sv_.queue->PendingCount();
        out["busy"]    = sv_.catalog->Busy();
        out["stores"]  = SaidJson(sv_.catalog->Busy() ? Said{Said::Tone::Plain, BusyText(*sv_.catalog)} : TroubleText(*sv_.catalog));
        out["ratio"]   = sv_.catalog->Busy() ? sv_.catalog->Now().ratio : 1.0;
        json tabs = json::object();
        for(const Source s : kSources) {
            using State = CatalogStore::State;
            const auto &l = sv_.catalog->Current(s);
            tabs[SourceKey(s)] = {{"count", sv_.catalog->AllFiles(s).size()}, {"at", sv_.catalog->Revision(s)}, {"state", l.state == State::NoSource ? "none" : l.state == State::Loading ? "loading" : l.state == State::Error ? "error" : "ready"},
                                  {"why", l.state == State::Error ? ErrorText(l.error, l.error_text) : l.message}};
        }
        out["tabs"]    = std::move(tabs);
        out["nand"]    = sv_.config->install_to_nand && pinx::install::CanInstall();
        out["updates"] = sv_.updates->All().size();
        out["updates_at"] = sv_.updates->Revision();
        out["library_at"] = sv_.library->Revision();
        out["side"]    = sv_.config->side_menu;
        if(const EntryRef best = BestRated(*sv_.catalog)) out["light"] = Card(*best);  // what lights the screens without a cover
        // Without the notes, which are long: they are asked once.
        static constexpr const char *kStates[] = {"idle", "checking", "latest", "available", "downloading", "ready", "failed"};
        const auto u = sv_.updater->Get();
        out["update"]  = {{"state", kStates[static_cast<std::size_t>(u.state)]}, {"said", SaidJson(SettingsTab::UpdateStatus(u))}, {"label", SettingsTab::UpdateLabel(u)}, {"version", u.version},
                          {"size", u.size}, {"done", u.done}, {"detail", u.detail}, {"where", Updater::KnowsSelf() ? "" : trf("update.where", {Updater::Target()})}};
        if(const BatteryInfo &b = Battery(); b.ok) out["battery"] = {{"percent", b.percent}, {"charging", b.charging}};
        out["target"]  = {DestinationName(false), DestinationName(true), TargetName(sv_.config->install_to_nand)};
    });
    if(!ok) return Fail(503, "busy");
    const SpaceInfo &sd = Space(false), &nand = Space(true);
    out["version"]  = APP_VERSION;
    out["space"]    = {{{"ok", sd.ok}, {"free", sd.free}, {"total", sd.total}}, {{"ok", nand.ok}, {"free", nand.free}, {"total", nand.total}}};
    out["reopens"]  = Updater::KnowsSelf() && envHasNextLoad();
    out["applet"]   = appletGetAppletType() != AppletType_Application && appletGetAppletType() != AppletType_SystemApplication;
    return Json(out);
}

// ---- Stores ---------------------------------------------------------------------

// The items never change once made, so taking them is only taking a list.
bool WebPanel::Refresh() {
    std::array<bool, kSourceCount> changed{};
    const bool ok = OnUi([&] {
        if(sv_.catalog->HasUnopenedFolders()) sv_.catalog->ScanFolders();  // as the search does
        for(const Source s : kSources) {
            const auto i = static_cast<std::size_t>(s);
            const auto now = sv_.catalog->Revision(s);
            if(now == shelves_[i].revision) continue;
            shelves_[i].revision = now;
            shelves_[i].all      = sv_.catalog->AllFiles(s);
            changed[i] = true;
        }
    });
    if(std::none_of(changed.begin(), changed.end(), [](bool c) { return c; })) return ok;
    ++shelves_at_;
    kinds_.Clear();
    for(const Source s : kSources) kinds_.Add(s, shelves_[static_cast<std::size_t>(s)].all);
    for(std::size_t i = 0; i < changed.size(); ++i) {
        if(!changed[i]) continue;
        auto &s = shelves_[i];
        s.items = s.all;
        s.by_id.clear();
        for(const auto &e : s.items) s.by_id.emplace(IdOf(*e), e);
        // What is in the queue is one file of the item: its page is the same.
        for(const auto &e : s.items) for(const auto *files : {&e->options, &e->updates, &e->dlcs}) for(const auto &f : *files) {
            if(!f->url.empty()) s.by_id.emplace(IdOf(f->url), e);
            for(const auto &o : f->options) s.by_id.emplace(IdOf(o->url), e);
        }
        std::stable_sort(s.items.begin(), s.items.end(), [](const EntryRef &a, const EntryRef &b) { return a->key < b->key; });
    }
    return ok;
}

EntryRef WebPanel::Find(const std::string &id) const {
    for(const auto &s : shelves_) if(const auto it = s.by_id.find(id); it != s.by_id.end()) return it->second;
    return nullptr;
}

// Without what comes after "#", which is only for the covers of the app. The icon of what is
// installed is in the console: Icon() gives it.
std::string WebPanel::Picture(const Entry &e) {
    if(e.icon_url.starts_with("title:") || e.icon_url.starts_with("nro:")) {
        const std::string id = IdOf(e.icon_url);
        icons_[id] = e.icon_url;
        return "/api/icon?id=" + id;
    }
    const std::string url = e.icon_url.substr(0, e.icon_url.find('#'));
    return url.starts_with("http") ? url : "";
}

WebPanel::Response WebPanel::Icon(const Request &r) {
    const auto it = icons_.find(r.Query("id"));
    std::string image = it == icons_.end() ? "" : CoverStore::InstalledIcon(it->second);
    if(image.empty()) return Fail(404, "icon");
    const char *type = image.starts_with("\x89PNG") ? "image/png" : "image/jpeg";
    return {200, std::move(image), type, {}, true};
}

json WebPanel::Card(const Entry &e, const std::string &badge) {
    return {{"id", IdOf(e)}, {"name", e.name}, {"icon", Picture(e)}, {"title", TitleId(e)}, {"kind", SourceKey(e.source)}, {"size", e.size}, {"version", e.version}, {"score", e.score},
            {"tag", e.source == Source::Ports ? e.ported_from : e.genres.empty() ? "" : e.genres.front()}, {"format", e.format}, {"badge", badge}};
}

bool WebPanel::Badges(const std::vector<EntryRef> &list, std::vector<std::string> &out) {
    return OnUi([&] { for(const auto &e : list) out.push_back(BadgeKey(sv_, *e)); });
}

WebPanel::Response WebPanel::Discover(const Request &r) {
    // What the page does not ask for is as in the app.
    std::string show = r.Query("show"), order = r.Query("order");
    const bool shows = r.query.contains("show"), orders = r.query.contains("order");
    if((!shows || !orders) && !OnUi([&] { if(!shows) show = sv_.config->discover; if(!orders) order = sv_.config->discover_order; })) return Fail(503, "busy");
    if(!Refresh()) return Fail(503, "busy");
    const auto only = ParseSource(show);
    const SortBy by = ParseSort(order, Showcase::kFirstOrder);
    if(const std::string of = show + " " + SortKey(by) + " " + pinx::catalog::ShortCode(pinx::catalog::MetadataLanguage()) + " " + std::to_string(shelves_at_); !showcase_ || showcase_of_ != of) {
        std::array<std::vector<EntryRef>, kSourceCount> lists;
        for(const Source s : kSources) if(!only || *only == s) lists[static_cast<std::size_t>(s)] = shelves_[static_cast<std::size_t>(s)].all;
        showcase_.emplace(std::move(lists), by);
        showcase_of_ = of;
    }
    json tops = json::array(), rows = json::array();
    for(const auto &e : showcase_->highlights) {
        json card = Card(*e);
        card.update({{"genre", e->genre}, {"publisher", e->publisher}, {"year", e->release_date / 10000}, {"description", e->description.substr(0, 700)}});
        tops.push_back(std::move(card));
    }
    for(const auto &row : showcase_->rows) {
        json items = json::array();
        for(const auto &e : row.items) items.push_back(Card(*e));
        rows.push_back({{"key", row.key}, {"arg", row.arg}, {"total", row.total}, {"items", std::move(items)}});
    }
    return Json({{"show", only ? show : ""}, {"order", SortKey(by)}, {"highlights", std::move(tops)}, {"rows", std::move(rows)}});
}

// The marks of the panel, with how many items each has: "" is of what the store does not say.
WebPanel::Response WebPanel::Filters(const Request &r) {
    const auto tab = ParseSource(r.Query("tab"));
    if(!tab) return Fail(400, "tab");
    if(!Refresh()) return Fail(503, "busy");
    std::map<std::string, std::size_t> genres, regions;
    std::array<std::size_t, BrowseTab::kBands> bands{};
    for(const auto &e : shelves_[static_cast<std::size_t>(*tab)].items) {
        ++regions[e->region];
        ++bands[static_cast<std::size_t>(BrowseTab::BandOf(*e))];
        if(e->genres.empty()) ++genres[""];
        for(const auto &g : e->genres) ++genres[g];
    }
    const auto list = [](const std::map<std::string, std::size_t> &counts) {
        std::vector<std::pair<std::string, std::size_t>> v(counts.begin(), counts.end());
        std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first.empty() != b.first.empty() ? b.first.empty() : Fold(a.first) < Fold(b.first); });
        json out = json::array();
        if(v.size() > 1 || (v.size() == 1 && !v.front().first.empty())) for(const auto &[name, n] : v) out.push_back({name, n});
        return out;
    };
    json out = {{"genre", list(genres)}, {"region", list(regions)}};
    if(*tab == Source::Games) out["band"] = bands;
    return Json(out);
}

WebPanel::Response WebPanel::Search(const Request &r) {
    if(!Refresh()) return Fail(503, "busy");
    const std::string genre = r.Query("genre"), text = Fold(r.Query("q"));
    if(genre.empty() && text.empty()) {
        SourceLists lists{};
        for(std::size_t i = 0; i < lists.size(); ++i) lists[i] = &shelves_[i].items;
        json genres = json::array();
        for(const auto &g : TopGenres(lists, 24)) genres.push_back({g.name, g.count, g.art ? Card(*g.art) : json()});
        return Json({{"genres", std::move(genres)}});
    }
    json rows = json::array();
    for(const Source s : kSources) {
        // At the start of the name, in it, and then in the rest.
        std::array<std::vector<EntryRef>, 3> ranks;
        for(const auto &e : shelves_[static_cast<std::size_t>(s)].items) {
            if(!genre.empty()) { if(Has(e->genres, genre)) ranks[0].push_back(e); continue; }
            if(const int rank = SearchRank(*e, text); rank >= 0) ranks[static_cast<std::size_t>(rank)].push_back(e);
        }
        json items = json::array();
        for(const auto &rank : ranks) for(const auto &e : rank) if(items.size() < kPage) items.push_back(Card(*e));
        rows.push_back({{"key", std::string("nav.") + SourceKey(s)}, {"total", ranks[0].size() + ranks[1].size() + ranks[2].size()}, {"items", std::move(items)}});
    }
    return Json({{"rows", std::move(rows)}});
}

WebPanel::Response WebPanel::Items(const Request &r) {
    const auto tab = ParseSource(r.Query("tab"));
    if(!tab) return Fail(400, "tab");
    if(!Refresh()) return Fail(503, "busy");
    const std::string text = Fold(r.Query("q"));
    const auto genres = Marked(r, "genre"), regions = Marked(r, "region"), bands = Marked(r, "band");
    const auto &all = shelves_[static_cast<std::size_t>(*tab)].items;
    std::vector<EntryRef> found;
    for(const auto &e : all) {
        if(!text.empty() && e->key.find(text) == std::string::npos && !StartsWord(e->hay, text)) continue;
        if(!genres.empty() && !(e->genres.empty() ? genres.contains("") : std::any_of(e->genres.begin(), e->genres.end(), [&](const std::string &g) { return genres.contains(g); }))) continue;
        if(!regions.empty() && !regions.contains(e->region)) continue;
        if(!bands.empty() && !bands.contains(std::to_string(BrowseTab::BandOf(*e)))) continue;
        found.push_back(e);
    }
    SortGrid(found, ParseSort(r.Query("sort"), BrowseTab::FirstOrder(*tab)), [](const EntryRef &e) -> const Entry & { return *e; }, [](const EntryRef &e) { return e->release_date; });

    const std::size_t from = std::min<std::size_t>(std::strtoul(r.Query("from").c_str(), nullptr, 10), found.size()), to = std::min(from + kPage, found.size());
    const std::vector<EntryRef> page(found.begin() + static_cast<std::ptrdiff_t>(from), found.begin() + static_cast<std::ptrdiff_t>(to));
    std::vector<std::string> badges;
    if(!Badges(page, badges)) return Fail(503, "busy");
    json items = json::array();
    for(std::size_t i = 0; i < page.size(); ++i) items.push_back(Card(*page[i], badges[i]));
    return Json({{"total", found.size()}, {"all", all.size()}, {"next", to}, {"items", std::move(items)}});
}

WebPanel::Response WebPanel::Item(const Request &r) {
    if(!Refresh()) return Fail(503, "busy");
    const std::string id = r.Query("id");
    const EntryRef e = Find(id);
    if(!e) return Fail(404, "item");
    std::string language;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        language = language_;
    }
    if(const std::string of = id + language; !lookup_ || of != found_of_) {
        found_of_ = of;
        found_at_ = Now();
        found_.reset();
        if(!lookup_) lookup_ = std::make_unique<DetailsMetadata>();
        lookup_->Start(e->title_id, pinx::catalog::LanguageOf(language));
    }
    if(auto now = lookup_->Take()) found_ = std::move(*now);
    const Entry shown = found_ ? DetailsTab::Present(*e, *found_) : *e;
    bool online = false;
    const auto shots = found_ ? DetailsTab::Shots(*found_, online) : std::vector<std::string>{};
    // The page asks again while something may still come.
    const bool more = e->title_id >> 56 == 1 && Now() - found_at_ < 9 && !(found_ && !(found_->online.name.empty() && found_->online.screenshots.empty()));
    const SpaceInfo space[2] = {Space(false), Space(true)};

    json out;
    const bool ok = OnUi([&] {
        using Choice = DetailsTab::Choice;
        const std::function<json(const std::vector<DetailsTab::Row> &, Choice)> list = [&](const auto &rows, Choice kind) {
            json all = json::array();
            for(const auto &row : rows) {
                const auto text = DetailsTab::TextOf(sv_, *e, row, kind);
                json j = {{"id", IdOf(row.file->url)}, {"name", text.name}, {"right", text.right}, {"info", text.info}, {"locked", text.locked}, {"size", row.file->size}};
                if(kind == Choice::Sources) j["file"] = Unescape(row.file->filename);
                if(row.sources.size() > 1) j["sources"] = list(DetailsTab::RowsOf(e, Choice::Sources, &row), Choice::Sources);
                all.push_back(std::move(j));
            }
            return all;
        };
        out = Card(shown, BadgeKey(sv_, *e));
        out["id"] = id;
        const auto action = DetailsTab::ActionFor(sv_, *e);
        const char *const whats[] = {"queue", "update", "downloads", ""};
        out["action"] = {{"label", action.label}, {"main", action.style == ButtonStyle::Primary}, {"what", whats[action.what]}};
        if(const auto &t = action.going) out["action"]["going"] = {{"percent", t->Percent()}, {"step", StepPercent(*t)}, {"left", t->seconds_left}};
        if(const auto *u = sv_.updates->For(*e)) out["update"] = u->key;
        json facts = json::array();
        for(const auto &[label, value] : DetailsTab::Facts(sv_, *e, shown)) facts.push_back({label, value});
        out["facts"]       = std::move(facts);
        out["kind_name"]   = KindName(e->source);
        out["score_platform"] = shown.score_platform;
        out["description"] = shown.description;
        out["changes"]     = e->changes;
        out["notes"]       = e->notes;
        std::vector<DetailsTab::Row> editions;
        if(e->options.empty()) { auto &only = editions.emplace_back(); only.owner = only.file = e; }
        else editions = DetailsTab::RowsOf(e, Choice::Editions);
        out["options"]     = list(editions, !e->options.empty() && DetailsTab::SameEditions(*e) ? Choice::Sources : Choice::Editions);
        out["same"]        = !e->options.empty() && DetailsTab::SameEditions(*e);
        out["loading"]     = DetailsTab::Loading(sv_, e->source);
        out["dlcs"]        = list(DetailsTab::RowsOf(e, Choice::Dlcs), Choice::Dlcs);
        out["updates"]     = list(DetailsTab::RowsOf(e, Choice::Updates), Choice::Updates);
        const bool nand = DetailsTab::ToNand(sv_, *e);
        const std::string dest = e->is_installable ? TargetName(nand) : DestinationName(false);
        out["dest"] = trf("details.dest", {dest});
        if(!shots.empty()) out["shots_from"] = DetailsTab::ShotsFrom(shots.front(), online);  // its words belong to this thread
        if(space[nand].ok) out["free"] = space[nand].free;
        if(const TransferRef t = sv_.queue->Find(*e)) {
            if(t->state == Transfer::State::Failed) out["said"] = SaidJson({Said::Tone::Bad, ProblemText(t->problem) + ". " + ProblemHelp(t->problem)});
            else if(const std::string notices = t->state == Transfer::State::Active ? NoticesText(*t) : ""; !notices.empty()) out["said"] = SaidJson({Said::Tone::Warn, Sentence(notices)});
        }
    });
    if(!ok) return Fail(503, "busy");
    out["more"]  = more;
    out["shots"] = shots;
    return Json(out);
}

WebPanel::Response WebPanel::Add(const Request &r) {
    const Asked j(r.body);
    const EntryRef e = Find(j.Text("id"));
    if(!e) return Fail(404, "item");
    // The file, and what it is of: an update and a DLC have a name of their own.
    const std::string file = j.Text("file");
    EntryRef item;
    const auto look = [&](const EntryRef &of) {
        if(item) return;
        if(of->options.empty() && IdOf(of->url) == file) item = of;
        for(const auto &o : of->options) if(!item && IdOf(o->url) == file) item = WithOption(*of, *o);
    };
    look(e);
    for(const auto &u : e->updates) look(u);
    for(const auto &d : e->dlcs) look(d);
    if(!item || item->url.empty()) return Fail(404, "file");
    const char *why = nullptr;
    const bool ok = OnUi([&] {
        if(const TransferRef t = sv_.queue->Find(item->url); t && (t->Pending() || t->state == Transfer::State::Done)) why = "there";
        else if(!sv_.queue->Add(item)) why = "name";
        else sv_.shell->Toast(trf("dl.toast", {item->name}));
    });
    return !ok ? Fail(503, "busy") : why ? Fail(409, why) : Json({{"ok", true}});
}

WebPanel::Response WebPanel::Queue(const Request &r) {
    const Asked j(r.body);
    const std::string id = j.Text("id"), what = j.Text("do");
    bool done = false;
    const bool ok = OnUi([&] {
        using S = Transfer::State;
        TransferRef t;
        for(const auto &o : sv_.queue->With({S::Waiting, S::Active, S::Done, S::Failed, S::Canceled})) if(IdOf(o->entry->url) == id) t = o;
        if(!t) return;
        done = true;
        if((what == "cancel" || what == "cancel_delete") && t->Pending()) sv_.queue->Cancel(t, what == "cancel_delete");
        else if(what == "remove") sv_.queue->Remove(t);
        else if(what == "retry") done = sv_.queue->Retry(t);
        else if(what == "first") sv_.queue->PutFirst(t);
        else done = false;
    });
    return !ok ? Fail(503, "busy") : done ? Json({{"ok", true}}) : Fail(409, "item");
}

// ---- What is in the console ------------------------------------------------------

WebPanel::Response WebPanel::Library() {
    if(!Refresh()) return Fail(503, "busy");
    json out;
    const bool ok = OnUi([&] {
        const auto state = sv_.library->GetState();
        json items = json::array();
        for(const auto &t : sv_.library->Titles()) {
            const Entry &e = *t.entry;
            const auto *origin = sv_.library->OriginOf(e);
            json j = Card(e);
            j.update({{"id", LibraryStore::KeyOf(e)}, {"kind", SourceKey(kinds_.Of(*sv_.library, e))}, {"publisher", e.publisher}, {"when", origin ? std::max(origin->when, t.when) : t.when},
                      {"homebrew", IsHomebrew(e)}, {"folder", t.folder.empty() ? "" : t.folder.substr(5)}, {"path", IsHomebrew(e) ? e.url.substr(5) : ""}, {"sd", t.sd}, {"nand", t.nand}});
            if(const auto *u = sv_.updates->For(e)) j["update"] = {{"from", u->from}, {"to", u->to}, {"state", UpdatePanel::Situation(sv_, *u)}};
            if(sv_.library->Removing() && SameTitle(*sv_.library->Removing(), e)) j["leaving"] = true;
            items.push_back(std::move(j));
        }
        out = {{"state", state == LibraryStore::State::Loading ? "loading" : state == LibraryStore::State::Error ? "error" : "ready"}, {"items", std::move(items)}, {"links", pinx::install::CanInstall()}};
        if(const Result rc = sv_.library->Error(); R_FAILED(rc)) out["error"] = ResultCode(rc);
    });
    return ok ? Json(out) : Fail(503, "busy");
}

// The same questions of the screen were already asked by the page.
WebPanel::Response WebPanel::DoLibrary(const Request &r) {
    const Asked j(r.body);
    const std::string id = j.Text("id"), what = j.Text("do");
    const char *why = nullptr;
    const bool ok = OnUi([&] {
        if(what == "reload") { sv_.library->Reload(); return; }
        const auto &all = sv_.library->Titles();
        const auto it = std::find_if(all.begin(), all.end(), [&](const Title &t) { return LibraryStore::KeyOf(*t.entry) == id; });
        if(it == all.end()) { why = "item"; return; }
        const Title t = *it;
        const bool homebrew = IsHomebrew(*t.entry);
        if(sv_.library->Writing()) { why = "wait"; return; }
        if(homebrew ? sv_.queue->Unpacking() : sv_.queue->Installing(t.entry->title_id)) { why = "installing"; return; }
        if(what == "play") {
            // What is on its way would stop, and there is nobody at the console to ask.
            if(sv_.queue->PendingCount() > 0) { why = "wait"; return; }
            launch_    = t.entry;
            launch_at_ = Now() + 0.7;  // the answer goes first
        } else if(what == "link" && homebrew && pinx::install::CanInstall()) {
            if(sv_.queue->Installing()) { why = "installing"; return; }
            sv_.queue->SetHold(true);
            sv_.library->MakeShortcut(t.entry, sv_.config->install_to_nand);
        } else if(what == "remove" || (what == "remove_folder" && !t.folder.empty())) {
            if(!homebrew && LibraryStore::IsRunning(*t.entry)) { why = "running"; return; }
            sv_.queue->SetHold(true);
            sv_.library->Remove(t.entry, what == "remove" ? "" : t.folder);
        } else why = "item";
    });
    return !ok ? Fail(503, "busy") : why ? Fail(409, why) : Json({{"ok", true}});
}

WebPanel::Response WebPanel::Updates() {
    json out;
    const SpaceInfo space[2] = {Space(false), Space(true)};
    const bool ok = OnUi([&] {
        json items = json::array();
        for(const auto &u : sv_.updates->All()) {
            json j = Card(*u.item);
            j.update({{"id", u.key}, {"from", u.from}, {"to", u.to}, {"state", UpdatePanel::Situation(sv_, u)}});
            // Many stores say nothing about an update: what is installed has its own picture.
            if(j["icon"] == "") j["icon"] = Picture(*u.title);
            const TransferRef t = sv_.queue->Find(u.item->url);
            j["moving"] = t && t->Pending();
            items.push_back(std::move(j));
        }
        const bool nand = sv_.config->install_to_nand && pinx::install::CanInstall();
        out = {{"items", std::move(items)}, {"left", sv_.updates->Left()}, {"bytes", sv_.updates->LeftBytes()}};
        if(space[nand].ok && sv_.updates->LeftBytes() >= space[nand].free) { out["short"] = DestinationName(nand); out["free"] = space[nand].free; }
    });
    return ok ? Json(out) : Fail(503, "busy");
}

WebPanel::Response WebPanel::DoUpdates(const Request &r) {
    const Asked j(r.body);
    const std::string id = j.Text("id"), what = j.Text("do");
    const char *why = nullptr;
    std::size_t started = 0;
    const bool ok = OnUi([&] {
        if(what == "all") { started = sv_.updates->StartAll(); if(started == 0) why = "name"; return; }
        const auto &all = sv_.updates->All();
        const auto it = std::find_if(all.begin(), all.end(), [&](const auto &u) { return u.key == id; });
        if(it == all.end()) { why = "item"; return; }
        if(what == "ignore") { if(!sv_.updates->Ignore(std::string(it->key), std::string(it->version))) why = "file"; }
        else if(what == "update") { started = sv_.updates->Start(*it); if(started == 0) why = "there"; }
        else why = "item";
    });
    return !ok ? Fail(503, "busy") : why ? Fail(409, why) : Json({{"started", started}});
}

WebPanel::Response WebPanel::Files() {
    json files = json::array();
    const bool ok = OnUi([&] { for(const auto &f : sv_.queue->SavedFiles()) files.push_back({{"file", f.name}, {"name", Unescape(f.name)}, {"partial", f.partial}, {"size", f.size}}); });
    return ok ? Json({{"files", std::move(files)}}) : Fail(503, "busy");
}

WebPanel::Response WebPanel::DoFile(const Request &r) {
    const std::string name = Asked(r.body).Text("file");
    bool done = false;
    const bool ok = OnUi([&] {
        // Only one of the list: a name could lead out of the folder.
        for(const auto &f : sv_.queue->SavedFiles()) if(f.name == name) { done = sv_.queue->DeleteFile(f.name); break; }
    });
    return !ok ? Fail(503, "busy") : done ? Json({{"ok", true}}) : Fail(409, "file");
}

WebPanel::Response WebPanel::Settings() {
    json out;
    const bool ok = OnUi([&] {
        const auto &cfg = *sv_.config;
        json stores = json::object();
        for(const Source s : kSources) {
            json list = json::array();
            for(const auto &c : CatalogsOf(cfg, s)) list.push_back({{"id", IdOf(c.url)}, {"name", sv_.catalog->CatalogName(s, c.url)}, {"on", c.enabled}, {"said", SaidJson(SettingsTab::StoreStatus(sv_, s, c.url))}});
            stores[SourceKey(s)] = std::move(list);
        }
        out = {{"stores", std::move(stores)}, {"choose", pinx::install::CanInstall()}, {"nand", cfg.install_to_nand}, {"delete_after", cfg.delete_after_install}, {"several", cfg.several_connections},
               {"ignored", cfg.ignored_updates.size()}, {"language", cfg.language}, {"side", cfg.side_menu}, {"auto", cfg.auto_update}, {"beta", cfg.beta_updates}};
    });
    return ok ? Json(out) : Fail(503, "busy");
}

WebPanel::Response WebPanel::DoSettings(const Request &r) {
    const Asked j(r.body);
    const std::string what = j.Text("set");
    const bool on = j.On("on");
    const char *why = nullptr;
    const bool ok = OnUi([&] {
        auto &cfg = *sv_.config;
        if(what == "dark") { sv_.shell->TurnScreenOff(); return; }
        if(what == "reload") { if(const auto s = ParseSource(j.Text("tab"))) sv_.catalog->Reload(*s); else why = "tab"; return; }
        if(what == "ignored") { if(!sv_.updates->ForgetIgnored()) why = "file"; return; }
        if(what == "store") {
            const auto s = ParseSource(j.Text("tab"));
            if(!s) { why = "tab"; return; }
            auto &list = CatalogsOf(cfg, *s);
            const auto it = FindStore(list, j.Text("id"));
            if(it == list.end()) { why = "item"; return; }
            if(it->enabled == on) return;
            it->enabled = on;
            if(!cfg.Save()) why = "file";
            sv_.catalog->Reload(*s);
            return;
        }
        if(what == "nand") cfg.install_to_nand = on && pinx::install::CanInstall();
        else if(what == "delete_after") cfg.delete_after_install = on;
        else if(what == "several") { cfg.several_connections = on; pinx::net::SetSeveralConnections(on); }
        else if(what == "side") cfg.side_menu = on;
        else if(what == "auto") cfg.auto_update = on;
        else if(what == "beta") cfg.beta_updates = on;
        else if(const std::string language = j.Text("value"); what == "language" && (language == "pt-BR" || language == "en-US" || language == "es")) {
            cfg.language = language;
            sv_.shell->LanguageChanged();
            std::lock_guard<std::mutex> lk(mtx_);
            language_ = language;
        } else { why = "item"; return; }
        if(!cfg.Save()) why = "file";
    });
    return !ok ? Fail(503, "busy") : why ? Fail(409, why) : Json({{"ok", true}});
}

WebPanel::Response WebPanel::Store(const Request &r) {
    const auto s = ParseSource(r.Query("tab"));
    if(!s) return Fail(409, "tab");
    json out;
    const bool ok = OnUi([&] {
        const auto &list = CatalogsOf(*sv_.config, *s);
        const auto it = FindStore(list, r.Query("id"));
        if(it == list.end()) return;
        const auto a = pinx::app::SplitAddress(it->url);
        out = {{"protocol", a.protocol}, {"host", a.host}, {"port", a.port}, {"path", a.path}, {"user", it->username}, {"has_password", !it->password.empty()}, {"name", it->name}, {"on", it->enabled}};
    });
    return !ok ? Fail(503, "busy") : out.is_null() ? Fail(409, "item") : Json(out);
}

WebPanel::Response WebPanel::StoreTry(const Request &r) {
    CatalogStore::Tried t;
    std::string said;
    const bool ok = OnUi([&] {
        t = sv_.catalog->LastTry();
        if(t.done) said = t.error == CatalogStore::Error::None ? SettingsTab::StoreHas(t.files, t.folders, t.message) : ErrorText(t.error, t.error_text);
    });
    if(!ok) return Fail(503, "busy");
    if(std::to_string(t.id) != r.Query("id")) return Fail(409, "tried");  // another one took its place
    if(!t.done) return Json({{"got", t.got}});
    const auto tone = t.error != CatalogStore::Error::None ? Said::Tone::Bad : t.files + t.folders == 0 ? Said::Tone::Warn : Said::Tone::Good;
    return Json({{"said", SaidJson({tone, said})}, {"names", t.names}, {"more", t.files + t.folders > t.names.size()}});
}

WebPanel::Response WebPanel::DoStore(const Request &r) {
    const Asked j(r.body);
    const std::string what = j.Text("do"), id = j.Text("id");
    const auto s = ParseSource(j.Text("tab"));
    if(!s) return Fail(409, "tab");
    const char *why = nullptr;
    json out = {{"ok", true}};
    const bool ok = OnUi([&] {
        auto &cfg  = *sv_.config;
        auto  next = cfg;  // takes the place of the settings only once it is on the card
        auto &list = CatalogsOf(next, *s);
        const auto it = FindStore(list, id);
        const bool there = it != list.end();
        bool reload = true;
        if(!there && (!id.empty() || what == "remove")) { why = "item"; return; }
        if(what == "remove") list.erase(it);
        else if(what == "save" || what == "try") {
            pinx::app::CatalogSource store;
            pinx::app::StoreAddress address;
            if((why = ReadStore(j, there ? &*it : nullptr, store, address))) return;
            if((why = pinx::app::StoreProblem(address, list, there ? it - list.begin() : -1))) return;
            if(what == "try") store.enabled = true;
            if(there) reload = store.url != it->url || store.username != it->username || store.password != it->password || store.enabled != it->enabled;
            if(there) *it = store;
            else list.push_back(store);
            if(what == "try") {
                const auto asked = sv_.catalog->Try(*s, store, next);
                if(asked == 0) why = "trying";
                out["id"] = std::to_string(asked);
                return;
            }
            out["id"] = IdOf(store.url);
        } else { why = "item"; return; }
        if(!next.Save()) { why = "file"; return; }
        CatalogsOf(cfg, *s) = std::move(list);
        if(reload) sv_.catalog->Reload(*s);
        sv_.shell->StoresChanged();
    });
    return !ok ? Fail(503, "busy") : why ? Fail(409, why) : Json(out);
}

WebPanel::Response WebPanel::Log(const Request &r) {
    const std::string name = r.Query("name");
    if(name != "network" && name != "covers") return Fail(404, "log");
    std::string text = pinx::app::ReadWhole(pinx::app::Config::Dir() + "/" + name + ".log");
    if(text.size() > kMaxLog) text.erase(0, text.size() - kMaxLog);
    return {200, text, "text/plain; charset=utf-8"};
}

// ---- A new version --------------------------------------------------------------

// The file is only received here; whether it is good is known in the end. What is refused is
// still read, or the browser would only see that the connection was lost.
std::unique_ptr<pinx::net::WebServer::Sink> WebPanel::Receive(const Request &r) {
    if(r.path != "/api/update" || r.method != "POST" || r.Header("x-newbrew") != "1" || !Trusted(r)) return nullptr;
    auto sink = std::make_unique<pinx::net::WebServer::Sink>();
    const auto refuse = [&](int status, const char *why) {
        sink->write = [](const char *, std::size_t) { return true; };
        sink->end   = [status, why](bool) { return Fail(status, why); };
        sink->refused = true;
        return std::move(sink);
    };
    if(!Inside(r)) return r.size > kMaxRefused ? nullptr : refuse(401, "login");
    used_.store(Now());
    if(r.size > kMaxNro) { auto s = refuse(413, "size"); s->write = [](const char *, std::size_t) { return false; }; return s; }
    if(restarting_.load() || (receiving_ && *receiving_)) return refuse(409, "receiving");
    const std::uint64_t free = pinx::download::FreeBytes("sdmc:/");
    if(free > 0 && free < r.size + (1 << 20)) return refuse(409, "space");

    // Another name until it is known to be good: the one sent before stays ready.
    const std::string ready = Updater::UploadFile(), path = ready + ".part";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if(!f) return refuse(409, "file");
    std::setvbuf(f, nullptr, _IOFBF, 512 * 1024);
    receiving_ = std::make_shared<bool>(true);
    auto good = std::make_shared<bool>(true);
    sink->write = [this, f, good](const char *data, std::size_t size) {
        used_.store(Now());
        return *good = std::fwrite(data, 1, size, f) == size;
    };
    sink->end = [this, f, good, path, ready, on = receiving_](bool whole) {
        *on = false;
        const bool closed = std::fclose(f) == 0 && *good;
        std::string version;
        const char *why = !closed ? "file" : !whole ? "cut" : !Updater::CheckUpload(path, version) ? "nro" : nullptr;
        if(!why) {
            std::error_code ec;
            std::filesystem::remove(ready, ec);
            std::filesystem::rename(path, ready, ec);
            if(ec) why = "file";
        }
        if(why) { std::remove(path.c_str()); return Fail(409, why); }
        sent_version_ = version;
        return Json({{"version", version}});
    };
    return sink;
}

WebPanel::Response WebPanel::Restart(const Request &r) {
    if(sent_version_.empty()) return Fail(409, "none");
    return LeaveFor(Leave::Sent, Asked(r.body).On("anyway"), [] { return true; });
}

WebPanel::Response WebPanel::Version() {
    Updater::Snapshot u;
    if(!OnUi([&] { u = sv_.updater->Get(); })) return Fail(503, "busy");
    return Json({{"version", u.version}, {"notes", SettingsTab::NotesText(u.notes)}});
}

// The page says what it wants, and not only that the button was pressed: the button may have
// become another one meanwhile.
WebPanel::Response WebPanel::DoVersion(const Request &r) {
    using State = Updater::State;
    const Asked j(r.body);
    const std::string what = j.Text("do");
    if(what == "apply") return LeaveFor(Leave::Found, j.On("anyway"), [this] { return sv_.updater->GetState() == State::Ready; });
    const char *why = nullptr;
    const bool ok = OnUi([&] {
        const auto u = sv_.updater->Get();
        const bool found = u.state == State::Available || (u.state == State::Failed && !u.version.empty());
        if(what == "check" && u.state != State::Ready) sv_.updater->Check(sv_.config->beta_updates);
        else if(what == "download" && found) sv_.updater->Download();
        else if(what == "cancel" && u.state == State::Downloading) sv_.updater->Cancel();
        else why = "update";
    });
    return !ok ? Fail(503, "busy") : why ? Fail(409, why) : Json({{"ok", true}});
}

WebPanel::Response WebPanel::LeaveFor(Leave to, bool anyway, const std::function<bool()> &can) {
    std::size_t pending = 0;
    bool there = false;
    const bool ok = OnUi([&] {
        there   = can();
        pending = sv_.queue->PendingCount();
        if(!there || (pending > 0 && !anyway)) return;
        restarting_.store(true);
        restart_to_ = to;
        restart_at_ = Now() + 0.7;  // the answer goes first
    });
    if(!ok) return Fail(503, "busy");
    if(!there) return Fail(409, "update");
    if(pending > 0 && !anyway) return Json({{"error", "pending"}, {"count", pending}}, 409);
    return Json({{"ok", true}});
}

}
