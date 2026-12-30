#include <ui/CoverStore.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sys/stat.h>

#include <SDL2/SDL_image.h>
#include <pu/Plutonium>

#include <app/FolderLimit.hpp>
#include <app/Nro.hpp>
#include <catalog/IdTable.hpp>
#include <catalog/IndexParser.hpp>
#include <net/HttpClient.hpp>
#include <ui/Motion.hpp>

namespace pinx::ui {
namespace {

constexpr const char *kDir = "sdmc:/switch/NewBrew/icons";
constexpr std::uint64_t kMaxOnCard = 256ull * 1024 * 1024;
constexpr std::size_t kMaxTextures = 72;           // about 24 MB of thumbnails
constexpr std::size_t kMaxScreenshotTextures = 2;
constexpr long        kMaxFile     = 16 * 1024 * 1024;
constexpr std::uint32_t kRetryFrames = 60 * 5, kMaxRetryFrames = 60 * 60;  // twice as long each time
// Where the icon of a game is, by its ID, and who fetches a public image for us.
constexpr char kIconsById[] = "https://tinfoil.media/ti/", kImageProxy[] = "https://wsrv.nl/?url=", kNLib[] = "https://api.nlib.cc/nx/";
constexpr s32 kBlurSide = 64, kScreenshotW = 1152, kScreenshotH = 648, kShotW = 416, kShotH = 234;

pinx::app::FolderLimit g_limit(kDir, kMaxOnCard);

std::string CachePath(const std::string &url) {
    std::uint64_t h = 14695981039346656037ULL;
    for(unsigned char c : url) { h ^= c; h *= 1099511628211ULL; }
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s/%016llx.jpg", kDir, static_cast<unsigned long long>(h));
    return buf;
}

std::string ReadFile(const std::string &path) {
    std::string out;
    FILE *f = std::fopen(path.c_str(), "rb");
    if(!f) return out;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if(n > 0 && n <= kMaxFile) {
        out.resize(static_cast<std::size_t>(n));
        if(std::fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
    }
    std::fclose(f);
    return out;
}

// Average down to the requested size. Covers use a center square; screenshots use the full image.
bool Decode(const std::string &bytes, CoverStore::Size size, s32 &w, s32 &h, std::vector<std::uint8_t> &rgba) {
    if(bytes.empty() || bytes.size() > kMaxFile) return false;
    SDL_Surface *raw = IMG_Load_RW(SDL_RWFromConstMem(bytes.data(), static_cast<int>(bytes.size())), 1);
    if(!raw) return false;
    if(raw->w <= 0 || raw->h <= 0 || static_cast<s64>(raw->w) * raw->h > 16 * 1024 * 1024) {
        SDL_FreeSurface(raw);
        return false;
    }
    SDL_Surface *s = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(raw);
    if(!s) return false;

    const bool small = size == CoverStore::Size::Shot, screenshot = small || size == CoverStore::Size::Screenshot;
    const s32 crop = std::min(s->w, s->h);
    const s32 src_w = screenshot ? s->w : crop, src_h = screenshot ? s->h : crop;
    const s32 ox = (s->w - src_w) / 2, oy = (s->h - src_h) / 2;
    const s32 side = size == CoverStore::Size::Large ? 480 : size == CoverStore::Size::Blur ? kBlurSide : 288;
    if(screenshot) {
        const double scale = std::min({1.0, static_cast<double>(small ? kShotW : kScreenshotW) / src_w, static_cast<double>(small ? kShotH : kScreenshotH) / src_h});
        w = std::max(1, static_cast<s32>(src_w * scale));
        h = std::max(1, static_cast<s32>(src_h * scale));
    } else w = h = std::min(crop, side);
    rgba.resize(static_cast<std::size_t>(w) * h * 4);
    for(s32 y = 0; y < h; ++y) {
        const s32 y0 = oy + static_cast<s32>(static_cast<s64>(y) * src_h / h);
        const s32 y1 = std::max(y0 + 1, oy + static_cast<s32>(static_cast<s64>(y + 1) * src_h / h));
        for(s32 x = 0; x < w; ++x) {
            const s32 x0 = ox + static_cast<s32>(static_cast<s64>(x) * src_w / w);
            const s32 x1 = std::max(x0 + 1, ox + static_cast<s32>(static_cast<s64>(x + 1) * src_w / w));
            u32 sum[4] = {};
            for(s32 sy = y0; sy < y1; ++sy) {
                const auto *p = static_cast<const Uint8 *>(s->pixels) + sy * s->pitch + x0 * 4;
                for(s32 sx = x0; sx < x1; ++sx, p += 4)
                    for(int c = 0; c < 4; ++c) sum[c] += p[c];
            }
            const u32 n = static_cast<u32>((x1 - x0) * (y1 - y0));
            auto *d = &rgba[(static_cast<std::size_t>(y) * w + x) * 4];
            for(int c = 0; c < 4; ++c) d[c] = static_cast<std::uint8_t>(sum[c] / n);
        }
    }
    SDL_FreeSurface(s);
    return true;
}

// Three box passes, near a gaussian, and a bit more color: it is used as light.
void Soften(std::vector<std::uint8_t> &rgba, s32 side) {
    constexpr s32 kRadius = 7;
    std::vector<std::uint8_t> other(rgba.size());
    for(int pass = 0; pass < 6; ++pass) {
        const bool across = pass % 2 == 0;
        for(s32 a = 0; a < side; ++a) for(s32 b = 0; b < side; ++b) for(int c = 0; c < 4; ++c) {
            u32 sum = 0;
            for(s32 d = -kRadius; d <= kRadius; ++d) {
                const s32 k = std::clamp(b + d, 0, side - 1);
                sum += rgba[static_cast<std::size_t>(across ? a * side + k : k * side + a) * 4 + c];
            }
            other[static_cast<std::size_t>(across ? a * side + b : b * side + a) * 4 + c] = static_cast<std::uint8_t>(sum / (2 * kRadius + 1));
        }
        rgba.swap(other);
    }
    for(std::size_t i = 0; i < rgba.size(); i += 4) {
        const s32 grey = (rgba[i] * 3 + rgba[i + 1] * 6 + rgba[i + 2]) / 10;
        for(int c = 0; c < 3; ++c) rgba[i + c] = static_cast<std::uint8_t>(std::clamp(grey + (rgba[i + c] - grey) * 14 / 10, 0, 255));
        rgba[i + 3] = 255;
    }
}

// Without the user and the password.
std::string HostOf(const std::string &url) {
    const auto start = url.find("://");
    const std::string host = start == std::string::npos ? url : url.substr(start + 3, url.find_first_of("/?#", start + 3) - start - 3);
    return host.substr(host.rfind('@') + 1);
}

std::string KeyOf(const std::string &url, CoverStore::Size size) {
    return (size == CoverStore::Size::Screenshot ? "S" : size == CoverStore::Size::Shot ? "P" : size == CoverStore::Size::Large ? "L" : size == CoverStore::Size::Blur ? "B" : "T") + url;
}

}

CoverStore::CoverStore() {
    IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG | IMG_INIT_WEBP);  // once, before the threads need it
    mkdir("sdmc:/switch/NewBrew", 0777);
    mkdir(kDir, 0777);
    for(std::size_t i = 0; i < threads_.size(); ++i) {
        Result rc = threadCreate(&threads_[i], Worker, this, nullptr, 1024 * 1024, 0x2E, static_cast<int>(1 + i));
        if(R_FAILED(rc)) rc = threadCreate(&threads_[i], Worker, this, nullptr, 1024 * 1024, 0x2E, -2);
        if(R_FAILED(rc)) continue;
        started_[i] = R_SUCCEEDED(threadStart(&threads_[i]));
        if(!started_[i]) threadClose(&threads_[i]);
    }
}

void CoverStore::Stop() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        stop_.store(true);
    }
    cv_.notify_all();
    for(std::size_t i = 0; i < threads_.size(); ++i) {
        if(!started_[i]) continue;
        threadWaitForExit(&threads_[i]);
        threadClose(&threads_[i]);
        started_[i] = false;
    }
}

void CoverStore::Release() {
    for(auto &[k, item] : items_) if(item.tex) SDL_DestroyTexture(item.tex);
    items_.clear();
}

SDL_Texture *CoverStore::Get(const std::string &url, Size size) {
    if(url.empty()) return nullptr;
    const std::string key = KeyOf(url, size);
    Item &item = items_[key];
    item.used = frame_;
    if(!item.tex && frame_ >= item.retry) {
        if(size == Size::Screenshot) wanted_.insert(wanted_.begin(), {key, url, size});
        else wanted_.push_back({key, url, size});
    }
    return item.tex;
}

bool CoverStore::Failed(const std::string &url, Size size) const {
    const auto it = items_.find(KeyOf(url, size));
    return it != items_.end() && !it->second.tex && frame_ < it->second.retry;
}

bool CoverStore::Missed(const std::string &url, Size size) const {
    const auto it = items_.find(KeyOf(url, size));
    return it != items_.end() && !it->second.tex && it->second.tries > 0;
}

SDL_Texture *CoverStore::Ready(const std::string &url, Size size) {
    const auto it = items_.find(KeyOf(url, size));
    if(it == items_.end() || !it->second.tex) return nullptr;
    it->second.used = frame_;
    return it->second.tex;
}

float CoverStore::Fade(const std::string &url, Size size) const {
    const auto it = items_.find(KeyOf(url, size));
    return it == items_.end() || !it->second.tex ? 0 : motion::EaseInOut(motion::Progress(it->second.born, 0.35));
}

void CoverStore::EndFrame() {
    std::vector<Decoded> ready;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const std::size_t n = std::min<std::size_t>(2, done_.size());
        ready.assign(std::make_move_iterator(done_.begin()), std::make_move_iterator(done_.begin() + n));
        done_.erase(done_.begin(), done_.begin() + n);
    }
    for(auto &d : ready) {
        if(d.key.starts_with('S')) {
            const auto it = items_.find(d.key);
            // The worker still caches the download, but upload only the screenshot being shown.
            if(it == items_.end() || it->second.used != frame_) continue;
        }
        Item &item = items_[d.key];
        if(item.tex) continue;
        if(d.w > 0) {
            item.tex = SDL_CreateTexture(pu::ui::render::GetMainRenderer(), SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STATIC, d.w, d.h);
            if(item.tex) {
                item.born = motion::Now();
                SDL_UpdateTexture(item.tex, nullptr, d.rgba.data(), d.w * 4);
                SDL_SetTextureBlendMode(item.tex, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(item.tex, SDL_ScaleModeLinear);
            }
        }
        if(!item.tex) {
            item.retry = frame_ + std::min(kMaxRetryFrames, kRetryFrames << std::min<std::uint32_t>(item.tries, 4));
            ++item.tries;
        }
        if(item.used == 0) item.used = frame_;
    }

    {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.clear();
        for(auto &w : wanted_) {
            const bool finished = std::any_of(done_.begin(), done_.end(), [&](const Decoded &d) { return d.key == w.key; });
            const bool repeated = std::any_of(queue_.begin(), queue_.end(), [&](const Request &r) { return r.key == w.key; });
            const bool failed   = items_[w.key].retry > frame_ || items_[w.key].tex;
            if(!finished && !repeated && !failed && !busy_.count(w.key)) queue_.push_back(std::move(w));
        }
        wanted_.clear();
        if(!queue_.empty()) cv_.notify_all();  // every frame, so a change of SetLight is noticed
    }

    // Forget covers that went by without loading; failed ones stay until their retry.
    std::erase_if(items_, [this](const auto &p) {
        return !p.second.tex && p.second.used < frame_ && p.second.retry <= frame_;
    });
    // Drop the oldest of each kind, never a texture shown in this frame.
    const auto trim = [&](bool screenshot, std::size_t limit) {
        std::size_t live = 0;
        for(const auto &[k, item] : items_) live += item.tex && k.starts_with('S') == screenshot;
        while(live > limit) {
            auto oldest = items_.end();
            for(auto it = items_.begin(); it != items_.end(); ++it) {
                if(it->first.starts_with('S') == screenshot && it->second.tex && it->second.used < frame_ &&
                   (oldest == items_.end() || it->second.used < oldest->second.used)) oldest = it;
            }
            if(oldest == items_.end()) return;
            SDL_DestroyTexture(oldest->second.tex);
            items_.erase(oldest);
            --live;
        }
    };
    trim(true, kMaxScreenshotTextures);
    trim(false, kMaxTextures);
    ++frame_;
}

void CoverStore::Worker(void *arg) {
    static_cast<CoverStore *>(arg)->Run();
}

void CoverStore::Run() {
    const bool extra = next_worker_.fetch_add(1) > 0;
    while(true) {
        Request req;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [this, extra] { return stop_.load() || (!queue_.empty() && !(extra && light_.load())); });
            if(stop_.load()) return;
            req = std::move(queue_.front());
            queue_.erase(queue_.begin());
            busy_.insert(req.key);
        }
        Decoded out;
        out.key = req.key;
        const bool ok = Load(req, out);
        if(ok && req.size == Size::Blur) Soften(out.rgba, out.w);
        if(!ok) { out.w = out.h = 0; out.rgba.clear(); }
        std::lock_guard<std::mutex> lk(mtx_);
        busy_.erase(req.key);
        done_.push_back(std::move(out));
    }
}

std::string CoverStore::InstalledIcon(const std::string &url) {
    if(url.starts_with("nro:")) return pinx::app::ReadNroIcon(url.substr(4));
    if(!url.starts_with("title:")) return "";
    // Of an installed game: the console already keeps it.
    const auto data = std::make_unique<NsApplicationControlData>();
    u64 size = 0;
    const Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, std::strtoull(url.c_str() + 6, nullptr, 16), data.get(), sizeof(*data), &size);
    if(R_FAILED(rc) || size <= sizeof(data->nacp)) return "";
    return std::string(reinterpret_cast<const char *>(data->icon), std::min<std::size_t>(size - sizeof(data->nacp), sizeof(data->icon)));
}

bool CoverStore::Load(const Request &r, Decoded &out) {
    if(r.url.starts_with("title:") || r.url.starts_with("nro:")) return Decode(InstalledIcon(r.url), r.size, out.w, out.h, out.rgba);

    // After "#" comes the title ID of a game. Many consoles block the servers of Nintendo on
    // purpose, and any other may be away: then the same icon comes from elsewhere.
    const std::size_t at   = r.url.rfind('#');
    const std::size_t mark = at != std::string::npos && pinx::catalog::ReadId(std::string_view(r.url).substr(at + 1)) != 0 ? at : std::string::npos;
    const std::string url  = r.url.substr(0, mark), path = CachePath(url);
    // What comes from elsewhere is kept by the ID: a store may give many games one address.
    const std::string by_id = mark == std::string::npos ? "" : CachePath(r.url.substr(mark));
    if(!url.empty() && Decode(ReadFile(path), r.size, out.w, out.h, out.rgba)) return true;
    if(!by_id.empty() && Decode(ReadFile(by_id), r.size, out.w, out.h, out.rgba)) return true;
    std::vector<std::string> from;
    if(!url.empty()) from.push_back(url);
    if(mark != std::string::npos) {
        const std::string id = r.url.substr(mark + 1), cdn = pinx::catalog::GameCoverUrl(std::strtoull(id.c_str(), nullptr, 16));
        if(!cdn.empty() && cdn != url) from.push_back(cdn);
        from.push_back(kIconsById + id + "/512/512/");
        if(!cdn.empty()) from.push_back(kImageProxy + cdn + "&w=512&h=512&output=jpg");
        from.push_back(kNLib + id + "/icon/512/512");
    }
    // Those that did not answer go last, in case it was the network.
    std::stable_partition(from.begin(), from.end(), [this](const std::string &u) { return !Away(u); });
    std::vector<std::string> silent;
    for(const auto &u : from) {
        if(stop_.load()) return false;
        bool none = false;
        if(Fetch(u, u == url ? path : by_id, r, out, &none)) {
            // The rest of the internet answers: it is those servers, and not the network.
            std::lock_guard<std::mutex> lk(log_mtx_);
            away_.erase(HostOf(u));
            for(const auto &s : silent) away_.insert(HostOf(s));
            return true;
        }
        if(none) silent.push_back(u);
    }
    return false;
}

bool CoverStore::Away(const std::string &url) {
    std::lock_guard<std::mutex> lk(log_mtx_);
    return away_.count(HostOf(url)) > 0;
}

// Why covers are missing, once per server: on the console there is no other way to know.
void CoverStore::Log(const std::string &url, const std::string &error) {
    const std::string host = HostOf(url);
    std::lock_guard<std::mutex> lk(log_mtx_);
    const bool first = logged_.empty();
    if(!logged_.insert(host).second) return;
    if(FILE *f = std::fopen("sdmc:/switch/NewBrew/covers.log", first ? "wb" : "ab")) {
        std::fprintf(f, "%s: %s\n", host.c_str(), error.c_str());
        std::fclose(f);
    }
}

bool CoverStore::Fetch(const std::string &url, const std::string &path, const Request &r, Decoded &out, bool *silent) {
    pinx::net::HttpOptions opts;
    opts.verify_tls         = r.size == Size::Screenshot || r.size == Size::Shot || url.starts_with(pinx::catalog::kGameCoverCdn) ||
                              url.starts_with(kIconsById) || url.starts_with(kImageProxy) || url.starts_with(kNLib) ||
                              url.starts_with("https://art.gametdb.com/switch/") ||
                              url.starts_with("https://raw.githubusercontent.com/Langegen/switch-game-collection/");
    opts.body_limit         = kMaxFile;
    opts.timeout_ms         = 10000;
    opts.connect_timeout_ms = 5000;
    opts.cancel             = [this] { return stop_.load(); };
    const pinx::net::HttpResponse res = pinx::net::Get(url, opts);
    if(!res.success || !Decode(res.body, r.size, out.w, out.h, out.rgba)) {
        if(stop_.load()) return false;
        if(silent) *silent = res.status_code == 0;
        Log(url, res.success ? "not an image" : res.error);
        return false;
    }

    // Written aside and renamed, so closing the app never leaves half a file.
    const std::string tmp = path + "." + r.key.substr(0, 1);
    if(FILE *f = std::fopen(tmp.c_str(), "wb")) {
        const bool ok = std::fwrite(res.body.data(), 1, res.body.size(), f) == res.body.size();
        std::fclose(f);
        std::remove(path.c_str());
        if(!ok || std::rename(tmp.c_str(), path.c_str()) != 0) std::remove(tmp.c_str());
        else g_limit.Added(res.body.size());
    }
    return true;
}

}
