#include <ui/CatalogStore.hpp>

#include <algorithm>
#include <cctype>
#include <unordered_set>

#include <catalog/IndexParser.hpp>
#include <catalog/TinfoilDecryptor.hpp>
#include <net/HttpClient.hpp>

namespace pinx::ui {
namespace {

constexpr std::size_t kStack = 2 * 1024 * 1024;

std::string PrettyFolder(const std::string &raw) {
    std::string s;
    for(std::size_t i = 0; i < raw.size(); ++i) {
        if(raw[i] == '%' && i + 2 < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
           std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            s += static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else s += raw[i];
    }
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

EntryRef MakeEntry(const pinx::catalog::CatalogItem &item, Source source) {
    auto e = std::make_shared<Entry>();
    e->is_directory = item.kind == pinx::catalog::EntryKind::Directory;
    e->name         = e->is_directory ? PrettyFolder(item.name) : item.name;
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
    e->source       = source;
    e->is_installable = !e->is_directory &&
        (e->format == "nsp" || e->format == "nsz" || e->format == "xci" || e->format == "xcz");
    e->genres = SplitGenres(e->genre);
    e->key    = Fold(e->name);
    e->hay    = Fold(e->publisher + "\n" + e->genre + "\n" + e->ported_from);
    return e;
}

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
    Source                   source;
    std::shared_ptr<Listing> target;
    std::string              url;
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
        opts.timeout_ms         = 20000;
        opts.connect_timeout_ms = 8000;
        opts.extra_headers.push_back("Accept: application/json");
        opts.cancel = [&job] { return job.cancel.load(); };

        pinx::net::HttpResponse res = pinx::net::Get(job.url, opts);
        if(job.cancel.load()) return;
        if(!res.success) {
            job.error      = Error::Network;
            job.error_text = res.error;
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
        const auto parsed = pinx::catalog::ParseIndex(res.body, job.url);
        if(!parsed.ok) {
            job.error      = Error::Invalid;
            job.error_text = parsed.error;
            return;
        }
        job.message = parsed.message;
        for(const auto &item : parsed.items) {
            if(job.cancel.load()) return;
            EntryRef e = MakeEntry(item, job.source);
            (e->is_directory ? job.folders : job.files).push_back(std::move(e));
        }
    }();
    job.done.store(true);
}

void CatalogStore::Fetch(Source s, const std::shared_ptr<Listing> &target) {
    target->state = State::Loading;
    target->error = Error::None;
    target->error_text.clear();
    ++At(s).revision;

    auto job = std::make_unique<Job>();
    job->source = s;
    job->target = target;
    job->url    = target->url;

    // Off the UI core when the process allows it, so parsing a big index does
    // not hold the frame.
    Result rc = threadCreate(&job->thread, Worker, job.get(), nullptr, kStack, 0x2D, 1);
    if(R_FAILED(rc)) rc = threadCreate(&job->thread, Worker, job.get(), nullptr, kStack, 0x2D, -2);
    if(R_FAILED(rc) || R_FAILED(threadStart(&job->thread))) {
        if(R_SUCCEEDED(rc)) threadClose(&job->thread);
        target->state = State::Error;
        target->error = Error::Thread;
        return;
    }
    jobs_.push_back(std::move(job));
}

void CatalogStore::Tick() {
    for(auto it = jobs_.begin(); it != jobs_.end();) {
        Job &job = **it;
        if(!job.done.load()) { ++it; continue; }
        threadWaitForExit(&job.thread);
        threadClose(&job.thread);
        if(!job.cancel.load()) {
            Listing &l   = *job.target;
            l.error      = job.error;
            l.error_text = std::move(job.error_text);
            l.message    = std::move(job.message);
            l.folders    = std::move(job.folders);
            l.files      = std::move(job.files);
            l.state      = job.error == Error::None ? State::Ready : State::Error;
            if(l.state == State::Ready) At(job.source).loaded[l.url] = job.target;
            RebuildAll(job.source);
            ++At(job.source).revision;
        }
        it = jobs_.erase(it);
    }
}

void CatalogStore::Stop() {
    for(auto &job : jobs_) job->cancel.store(true);
    for(auto &job : jobs_) {
        threadWaitForExit(&job->thread);
        threadClose(&job->thread);
    }
    jobs_.clear();
}

void CatalogStore::Reload(Source s) {
    for(auto &job : jobs_) if(job->source == s) job->cancel.store(true);
    SourceData &d = At(s);
    d.stack.clear();
    d.loaded.clear();
    d.all.clear();
    ++d.revision;

    auto root = std::make_shared<Listing>();
    root->url = s == Source::Ports ? config_->EffectiveServerUrl() : config_->games_url;
    d.stack.push_back(root);
    if(root->url.empty()) root->state = State::NoSource;
    else Fetch(s, root);
}

void CatalogStore::Retry(Source s) {
    SourceData &d = At(s);
    if(d.stack.empty()) { Reload(s); return; }
    if(d.stack.back()->state == State::Loading) return;
    if(d.stack.back()->url.empty()) Reload(s);
    else Fetch(s, d.stack.back());
}

void CatalogStore::Open(Source s, const EntryRef &folder) {
    SourceData &d = At(s);
    if(const auto it = d.loaded.find(folder->url); it != d.loaded.end() && it->second->state == State::Ready) {
        d.stack.push_back(it->second);
        ++d.revision;
        return;
    }
    auto l  = std::make_shared<Listing>();
    l->url  = folder->url;
    l->name = folder->name;
    d.stack.push_back(l);
    Fetch(s, l);
}

bool CatalogStore::Up(Source s) {
    SourceData &d = At(s);
    if(d.stack.size() < 2) return false;
    for(auto &job : jobs_) if(job->target == d.stack.back()) job->cancel.store(true);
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

void CatalogStore::RebuildAll(Source s) {
    SourceData &d = At(s);
    d.all.clear();
    std::unordered_set<std::string> seen;
    auto add = [&](const Listing &l) {
        for(const auto &e : l.files) if(seen.insert(e->url).second) d.all.push_back(e);
    };
    if(!d.stack.empty()) add(*d.stack.front());
    for(const auto &[url, l] : d.loaded) add(*l);
}

bool CatalogStore::HasUnopenedFolders() const {
    for(const auto &d : data_) {
        for(const auto &[url, l] : d.loaded)
            for(const auto &f : l->folders)
                if(!d.loaded.count(f->url)) return true;
    }
    return false;
}

}
