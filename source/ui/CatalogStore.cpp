#include <ui/CatalogStore.hpp>

#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include <app/I18n.hpp>
#include <catalog/IndexParser.hpp>
#include <catalog/TinfoilDecryptor.hpp>
#include <net/HttpClient.hpp>

namespace pinx::ui {
namespace {

constexpr std::size_t kStack = 2 * 1024 * 1024;
constexpr std::size_t kMaxRunning = 2;  // the console has few network sessions

std::string PrettyFolder(const std::string &raw) {
    std::string s = Unescape(raw);
    for(const char *ext : {".json", ".tfl"}) {
        const std::string e = ext;
        if(s.size() > e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0) s.erase(s.size() - e.size());
    }
    return s;
}

std::vector<std::string> SplitGenres(const std::string &genre) {
    std::vector<std::string> out;
    std::size_t from = 0;
    while(from <= genre.size()) {
        std::size_t to = genre.find(',', from);
        if(to == std::string::npos) to = genre.size();
        std::size_t a = from, b = to;
        while(a < b && std::isspace(static_cast<unsigned char>(genre[a]))) ++a;
        while(b > a && std::isspace(static_cast<unsigned char>(genre[b - 1]))) --b;
        if(b > a) {
            std::string g = genre.substr(a, b - a);
            if(std::find(out.begin(), out.end(), g) == out.end()) out.push_back(std::move(g));
        }
        from = to + 1;
    }
    return out;
}

EntryRef MakeEntry(const pinx::catalog::CatalogItem &item, Source source, const std::string &catalog) {
    auto e = std::make_shared<Entry>();
    e->is_directory = item.kind == pinx::catalog::EntryKind::Directory;
    e->name         = e->is_directory ? PrettyFolder(item.name) : item.name == item.filename ? Unescape(item.name) : item.name;
    e->url          = item.url;
    e->icon_url     = item.icon_url;
    e->filename     = item.filename.empty() ? item.name : item.filename;
    e->format       = item.format;
    e->version      = item.version;
    e->sha256       = item.sha256;
    e->size         = item.size;
    e->title_id     = item.title_id;
    e->size_authoritative = item.size_authoritative;
    e->description  = item.description;
    e->notes        = item.notes;
    e->publisher    = item.publisher;
    e->region       = item.region;
    e->genre        = item.genre;
    e->ported_from  = item.ported_from;
    e->release_date = item.release_date;
    e->headers      = item.headers;
    e->source       = source;
    e->is_installable = !e->is_directory &&
        (e->format == "nsp" || e->format == "nsz" || e->format == "xci" || e->format == "xcz");
    e->genres = SplitGenres(e->genre);
    e->key    = Fold(e->name);
    e->hay    = Fold(e->publisher + "\n" + e->genre + "\n" + e->ported_from);
    e->catalog    = catalog;
    e->match_id   = e->title_id ? e->title_id : pinx::catalog::FindTitleId(Unescape(e->filename));
    e->match_name = e->key;
    const std::string ext = "." + e->format;
    if(ext.size() > 1 && e->match_name.size() > ext.size() && e->match_name.ends_with(ext))
        e->match_name.erase(e->match_name.size() - ext.size());
    return e;
}

EntryRef MergeGroup(const std::vector<EntryRef> &group) {
    if(group.size() == 1) return group.front();
    auto m = std::make_shared<Entry>(*group.front());
    bool changed = false;
    for(const auto &o : group) {
        // Without a name in the catalog, the entry shows the file name.
        if(m->name == Unescape(m->filename) && o->name != Unescape(o->filename)) { m->name = o->name; changed = true; }
        for(const auto field : {&Entry::publisher, &Entry::ported_from, &Entry::genre})
            if(((*m).*field).empty() && !((*o).*field).empty()) { (*m).*field = (*o).*field; changed = true; }
        for(const auto field : {&Entry::icon_url, &Entry::description, &Entry::notes, &Entry::region})
            if(((*m).*field).empty()) (*m).*field = (*o).*field;
        if(m->size == 0) m->size = o->size;
        if(m->release_date == 0) m->release_date = o->release_date;
    }
    if(changed) {
        m->genres = SplitGenres(m->genre);
        m->key    = Fold(m->name);
        m->hay    = Fold(m->publisher + "\n" + m->genre + "\n" + m->ported_from);
    }
    m->options = group;
    return m;
}

// Joins the files that are the same item: same title ID or, for a file without
// one, same name. The options keep the order of |raw|.
std::vector<EntryRef> MergeFiles(const std::vector<EntryRef> &raw) {
    constexpr std::size_t kSeveral = static_cast<std::size_t>(-1);
    std::vector<std::vector<EntryRef>> groups;
    std::unordered_set<std::string_view> urls;
    std::unordered_map<std::uint64_t, std::size_t> by_id;
    std::unordered_map<std::string_view, std::size_t> id_name, plain_name;
    urls.reserve(raw.size());
    groups.reserve(raw.size());

    for(const auto &e : raw) {
        if(!e->match_id || !urls.insert(e->url).second) continue;
        const auto [it, fresh] = by_id.try_emplace(e->match_id, groups.size());
        if(fresh) groups.emplace_back();
        groups[it->second].push_back(e);
        const auto [name, first] = id_name.try_emplace(e->match_name, it->second);
        if(!first && name->second != it->second) name->second = kSeveral;
    }
    for(const auto &e : raw) {
        if(e->match_id || !urls.insert(e->url).second) continue;
        // A name shared by several title IDs does not tell which one this is.
        if(const auto it = id_name.find(e->match_name); it != id_name.end() && it->second != kSeveral) {
            groups[it->second].push_back(e);
            continue;
        }
        const auto [it, fresh] = plain_name.try_emplace(e->match_name, groups.size());
        if(fresh) groups.emplace_back();
        groups[it->second].push_back(e);
    }

    std::vector<EntryRef> out;
    out.reserve(groups.size());
    for(const auto &g : groups) out.push_back(MergeGroup(g));
    return out;
}

// Folders with the same name become one.
std::vector<EntryRef> MergeFolders(const std::vector<EntryRef> &raw) {
    std::vector<std::vector<EntryRef>> groups;
    std::unordered_set<std::string_view> urls;
    std::unordered_map<std::string_view, std::size_t> by_name;
    for(const auto &e : raw) {
        if(!urls.insert(e->url).second) continue;
        const auto [it, fresh] = by_name.try_emplace(e->key, groups.size());
        if(fresh) groups.emplace_back();
        groups[it->second].push_back(e);
    }
    std::vector<EntryRef> out;
    for(const auto &g : groups) out.push_back(MergeGroup(g));
    return out;
}

std::string HostOf(const std::string &url) {
    const auto scheme = url.find("://");
    std::string host = scheme == std::string::npos ? url : url.substr(scheme + 3);
    host = host.substr(0, host.find_first_of("/?#"));
    if(const auto at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
    return host.empty() ? url : host;
}

}

bool SameItem(const Entry &a, const Entry &b) {
    if(a.url == b.url) return true;
    for(const auto &o : a.options) {
        if(o->url == b.url) return true;
        for(const auto &p : b.options) if(o->url == p->url) return true;
    }
    for(const auto &p : b.options) if(p->url == a.url) return true;
    return false;
}

EntryRef WithOption(const Entry &item, const Entry &option) {
    auto e = std::make_shared<Entry>(item);
    e->url            = option.url;
    e->filename       = option.filename;
    e->format         = option.format;
    e->version        = option.version;
    e->sha256         = option.sha256;
    e->size           = option.size;
    e->title_id       = option.title_id;
    e->catalog        = option.catalog;
    e->headers        = option.headers;
    e->is_installable = option.is_installable;
    e->size_authoritative = option.size_authoritative;
    e->options.clear();
    return e;
}

std::string Fold(const std::string &s) {
    // Base letters of U+00C0..U+00FF; '*' keeps the original bytes.
    static constexpr char kLatin[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts"
                                     "aaaaaaaceeeeiiiidnooooo*ouuuuyty";
    std::string out;
    out.reserve(s.size());
    for(std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if(c == 0xC3 && i + 1 < s.size()) {
            const auto d = static_cast<unsigned char>(s[i + 1]);
            if(d >= 0x80 && d < 0xC0 && kLatin[d - 0x80] != '*') {
                out += kLatin[d - 0x80];
                ++i;
                continue;
            }
        }
        out += c < 0x80 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
    }
    return out;
}

struct CatalogStore::Job {
    Thread                   thread{};
    bool                     started = false;
    Source                   source;
    PartRef                  target;
    std::string              url, catalog;
    HeaderList               headers;
    std::atomic<bool>        cancel{false};
    std::atomic<bool>        done{false};

    // Written by the worker before |done|, read by the UI thread after it.
    Error                 error = Error::None;
    std::string           error_text, message;
    std::vector<EntryRef> folders, files;
};

CatalogStore::CatalogStore(const pinx::app::Config *config) : config_(config) {}
CatalogStore::~CatalogStore() { Stop(); }

void CatalogStore::Worker(void *arg) {
    auto &job = *static_cast<Job *>(arg);
    [&] {
        pinx::net::HttpOptions opts;
        opts.verify_tls         = false;
        opts.timeout_ms         = 120000;  // a big index on a slow network
        opts.stall_timeout_s    = 20;
        opts.connect_timeout_ms = 8000;
        opts.extra_headers.push_back("Accept: application/json");
        if(job.headers) opts.extra_headers.insert(opts.extra_headers.end(), job.headers->begin(), job.headers->end());
        opts.cancel = [&job] { return job.cancel.load(); };

        pinx::net::HttpResponse res = pinx::net::Get(job.url, opts);
        if(job.cancel.load()) return;
        if(!res.success) {
            const bool refused = res.status_code == 401 || res.status_code == 403;
            job.error      = refused ? Error::Login : res.no_host ? Error::NoHost : Error::Network;
            job.error_text = res.error;
            // The store may say why, in the index format.
            const auto start = res.body.find_first_not_of(" \t\r\n");
            if(refused && start != std::string::npos && res.body[start] == '{') {
                const auto said = pinx::catalog::ParseIndex(res.body, job.url);
                if(!said.ok) job.error_text = said.error;
            }
            return;
        }
        if(res.body.compare(0, 7, "TINFOIL") == 0) {
            auto plain = pinx::catalog::TryTinfoilDecrypt(res.body);
            if(!plain) {
                job.error = Error::Locked;
                return;
            }
            res.body = std::move(*plain);
        }
        if(const auto start = res.body.find_first_not_of(" \t\r\n"); start != std::string::npos && res.body[start] == '<') {
            job.error = Error::Page;
            return;
        }
        const auto parsed = pinx::catalog::ParseIndex(res.body, job.url);
        if(!parsed.ok) {
            job.error      = Error::Invalid;
            job.error_text = parsed.error;
            return;
        }
        job.message = parsed.message;
        for(const auto &item : parsed.items) {
            if(job.cancel.load()) return;
            EntryRef e = MakeEntry(item, job.source, job.catalog);
            (e->is_directory ? job.folders : job.files).push_back(std::move(e));
        }
    }();
    job.done.store(true);
}

void CatalogStore::Fetch(Source s, const PartRef &target, bool first) {
    target->state = State::Loading;
    target->error = Error::None;
    target->error_text.clear();

    auto job = std::make_unique<Job>();
    job->source  = s;
    job->target  = target;
    job->url     = pinx::catalog::DirectUrl(target->url);
    job->catalog = target->catalog;
    job->headers = target->headers;
    jobs_.insert(first ? jobs_.begin() : jobs_.end(), std::move(job));
}

void CatalogStore::StartJobs() {
    std::erase_if(jobs_, [](const auto &j) { return !j->started && j->cancel.load(); });
    std::size_t running = static_cast<std::size_t>(std::count_if(jobs_.begin(), jobs_.end(), [](const auto &j) { return j->started; }));
    for(auto it = jobs_.begin(); it != jobs_.end() && running < kMaxRunning;) {
        Job &job = **it;
        if(job.started) { ++it; continue; }
        // Off the UI core when the process allows it, so parsing a big index does
        // not hold the frame.
        Result rc = threadCreate(&job.thread, Worker, &job, nullptr, kStack, 0x2D, 1);
        if(R_FAILED(rc)) rc = threadCreate(&job.thread, Worker, &job, nullptr, kStack, 0x2D, -2);
        if(R_FAILED(rc) || R_FAILED(threadStart(&job.thread))) {
            if(R_SUCCEEDED(rc)) threadClose(&job.thread);
            const Source  s      = job.source;
            const PartRef target = job.target;
            it = jobs_.erase(it);
            target->state = State::Error;
            target->error = Error::Thread;
            Update(s, target);
            continue;
        }
        job.started = true;
        ++running;
        ++it;
    }
}

void CatalogStore::Tick() {
    for(auto it = jobs_.begin(); it != jobs_.end();) {
        Job &job = **it;
        if(!job.started || !job.done.load()) { ++it; continue; }
        threadWaitForExit(&job.thread);
        threadClose(&job.thread);
        if(!job.cancel.load()) {
            Part &p      = *job.target;
            p.error      = job.error;
            p.error_text = std::move(job.error_text);
            p.message    = std::move(job.message);
            p.folders    = std::move(job.folders);
            p.files      = std::move(job.files);
            p.state      = job.error == Error::None ? State::Ready : State::Error;
            Update(job.source, job.target);
        }
        it = jobs_.erase(it);
    }
    StartJobs();
}

void CatalogStore::Stop() {
    for(auto &job : jobs_) job->cancel.store(true);
    for(auto &job : jobs_) {
        if(!job->started) continue;
        threadWaitForExit(&job->thread);
        threadClose(&job->thread);
    }
    jobs_.clear();
}

void CatalogStore::Combine(Listing &l) {
    std::vector<EntryRef> folders, files;
    l.loading = l.failed = 0;
    l.error   = Error::None;
    l.error_text.clear();
    l.message.clear();
    for(const auto &p : l.parts) {
        if(p->state == State::Loading) { ++l.loading; continue; }
        if(p->state == State::Error) {
            if(l.failed++ == 0) { l.error = p->error; l.error_text = p->error_text; }
            continue;
        }
        if(l.message.empty()) l.message = p->message;
        folders.insert(folders.end(), p->folders.begin(), p->folders.end());
        files.insert(files.end(), p->files.begin(), p->files.end());
    }
    l.folders = MergeFolders(folders);
    l.files   = MergeFiles(files);
    const bool empty = l.folders.empty() && l.files.empty();
    if(l.parts.empty())                             l.state = State::NoSource;
    else if(empty && l.loading > 0)                 l.state = State::Loading;
    else if(empty && l.failed > 0)                  l.state = State::Error;
    else                                            l.state = State::Ready;
}

void CatalogStore::Update(Source s, const PartRef &changed) {
    SourceData &d = At(s);
    for(std::size_t i = 0; i < d.stack.size(); ++i) {
        Listing &l = *d.stack[i];
        if(std::find(l.parts.begin(), l.parts.end(), changed) == l.parts.end()) continue;
        if(i > 0 && changed->state == State::Ready) d.loaded[changed->url] = changed;
        Combine(l);
    }
    RebuildAll(s);
    ++d.revision;
}

void CatalogStore::Reload(Source s) {
    std::vector<pinx::net::Login> logins;
    for(const auto *list : {&config_->games, &config_->ports})
        for(const auto &c : *list) if(!c.username.empty() || !c.password.empty()) logins.push_back({c.url, c.username, c.password});
    pinx::net::SetLogins(std::move(logins));

    for(auto &job : jobs_) if(job->source == s) job->cancel.store(true);
    SourceData &d = At(s);
    d.stack.clear();
    d.loaded.clear();
    d.all.clear();
    ++d.revision;

    auto root = std::make_shared<Listing>();
    root->url = "/";
    auto add = [&](const std::string &catalog, const std::string &url) {
        auto p = std::make_shared<Part>();
        p->catalog = catalog;
        p->url     = url;
        root->parts.push_back(p);
        Fetch(s, p);
    };
    if(s == Source::Ports && config_->default_ports) add("", pinx::app::Config::DefaultPortsUrl());
    for(const auto &c : s == Source::Ports ? config_->ports : config_->games) add(c.url, c.url);
    Combine(*root);
    d.stack.push_back(root);
    StartJobs();
}

void CatalogStore::Retry(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty() || d.stack.back()->parts.empty()) { Reload(s); return; }
    Listing &l = *d.stack.back();
    if(l.loading > 0) return;
    const bool only_failed = l.failed > 0;
    for(const auto &p : l.parts) if(!only_failed || p->state == State::Error) Fetch(s, p);
    Combine(l);
    ++d.revision;
    StartJobs();
}

void CatalogStore::RetryFailed(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty()) return;
    Listing &root = *d.stack.front();
    if(root.failed == 0) return;
    for(const auto &p : root.parts) if(p->state == State::Error) Fetch(s, p);
    Combine(root);
    ++d.revision;
    StartJobs();
}

void CatalogStore::Open(Source s, const EntryRef &folder) {
    SourceData &d = At(s);
    auto l  = std::make_shared<Listing>();
    l->url  = folder->url;
    l->name = folder->name;
    auto add = [&](const Entry &e) {
        if(const auto it = d.loaded.find(e.url); it != d.loaded.end() && it->second->state == State::Ready) {
            l->parts.push_back(it->second);
            return;
        }
        auto p = std::make_shared<Part>();
        p->catalog = e.catalog;
        p->url     = e.url;
        p->headers = e.headers;
        l->parts.push_back(p);
        Fetch(s, p, true);  // the user is waiting for this one
    };
    if(folder->options.empty()) add(*folder);
    else for(const auto &o : folder->options) add(*o);
    Combine(*l);
    d.stack.push_back(l);
    ++d.revision;
    StartJobs();
}

bool CatalogStore::Up(Source s) {
    SourceData &d = At(s);
    if(d.stack.size() < 2) return false;
    const auto &parts = d.stack.back()->parts;
    for(auto &job : jobs_)
        if(std::find(parts.begin(), parts.end(), job->target) != parts.end()) job->cancel.store(true);
    d.stack.pop_back();
    ++d.revision;
    return true;
}

const CatalogStore::Listing &CatalogStore::Current(Source s) const {
    static const Listing kEmpty;
    const SourceData &d = At(s);
    return d.stack.empty() ? kEmpty : *d.stack.back();
}

std::string CatalogStore::Path(Source s) const {
    std::string out;
    const auto &stack = At(s).stack;
    for(std::size_t i = 1; i < stack.size(); ++i) out += " / " + stack[i]->name;
    return out;
}

const CatalogStore::Part *CatalogStore::Root(Source s, const std::string &catalog) const {
    const SourceData &d = At(s);
    if(!d.stack.empty())
        for(const auto &p : d.stack.front()->parts) if(p->catalog == catalog) return p.get();
    return nullptr;
}

std::string CatalogStore::CatalogName(Source s, const std::string &catalog) const {
    if(catalog.empty()) return pinx::i18n::tr("settings.default_server");
    std::unordered_map<std::string, int> used;
    for(const auto &c : s == Source::Ports ? config_->ports : config_->games) {
        const std::string name = c.name.empty() ? HostOf(c.url) : c.name;
        const int n = ++used[name];
        if(c.url == catalog) return n == 1 ? name : name + " (" + std::to_string(n) + ")";
    }
    return HostOf(catalog);  // removed since
}

EntryRef CatalogStore::Latest(const EntryRef &e) const {
    for(const auto &o : At(e->source).all) if(SameItem(*o, *e)) return o;
    return e;
}

void CatalogStore::RebuildAll(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty()) { d.all.clear(); return; }
    const Listing &root = *d.stack.front();
    if(d.loaded.empty()) { d.all = root.files; return; }
    // By catalog, so the options follow the order in Settings.
    std::vector<EntryRef> raw;
    for(const auto &p : root.parts) {
        if(p->state == State::Ready) raw.insert(raw.end(), p->files.begin(), p->files.end());
        for(const auto &[url, l] : d.loaded)
            if(l->catalog == p->catalog && l->state == State::Ready) raw.insert(raw.end(), l->files.begin(), l->files.end());
    }
    d.all = MergeFiles(raw);
}

bool CatalogStore::HasUnopenedFolders() const {
    for(const auto &d : data_) {
        auto unopened = [&](const Part &p) {
            return std::any_of(p.folders.begin(), p.folders.end(), [&](const EntryRef &f) { return !d.loaded.count(f->url); });
        };
        if(!d.stack.empty())
            for(const auto &p : d.stack.front()->parts) if(unopened(*p)) return true;
        for(const auto &[url, p] : d.loaded) if(unopened(*p)) return true;
    }
    return false;
}

}
