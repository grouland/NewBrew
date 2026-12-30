#include <ui/DetailsMetadata.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <nlohmann/json.hpp>
#include <net/HttpClient.hpp>

namespace pinx::ui {
namespace {
using pinx::catalog::GameMetadata;
using pinx::catalog::Language;
using Clock = std::chrono::steady_clock;
using json = nlohmann::json;

std::uint64_t Base(std::uint64_t id) {
    const auto suffix = id & 0xFFF;
    if(suffix == 0x800) return id ^ 0x800;
    if(suffix > 0 && suffix < 0x800) return (id ^ 0x1000) & ~0xFFFULL;
    return id;
}

void Fill(GameMetadata &into, const GameMetadata &from) {
    for(auto field : {&GameMetadata::genre, &GameMetadata::description, &GameMetadata::publisher,
                      &GameMetadata::icon, &GameMetadata::banner})
        if((into.*field).empty()) into.*field = from.*field;
    if(into.screenshots.empty()) into.screenshots = from.screenshots;
}

GameMetadata Parse(const std::string &body, std::string_view id) {
    GameMetadata result;
    const auto doc = json::parse(body, nullptr, false);
    if(!doc.is_object()) return result;
    const auto field = [&](const char *key) {
        const auto it = doc.find(key);
        if(it == doc.end() || !it->is_string() || it->get_ref<const std::string &>().size() > 16000) return std::string{};
        return it->get<std::string>();
    };
    if(field("id") != id) return result;
    const auto media = [](std::string url) {
        if(url.starts_with("http://api.nlib.cc/nx/")) url.insert(4, "s");
        if(url.size() <= 1024 && (url.starts_with("https://api.nlib.cc/nx/") ||
            url.starts_with("https://img-eshop.cdn.nintendo.net/i/"))) return url;
        return std::string{};
    };
    result.name = field("name");
    result.description = field("description");
    if(result.description.empty()) result.description = field("intro");
    result.publisher = field("publisher");
    result.icon = media(field("icon"));
    result.banner = media(field("banner"));
    if(const auto categories = doc.find("category"); categories != doc.end() && categories->is_array()) {
        for(const auto &item : *categories) {
            if(!item.is_string()) continue;
            const auto &name = item.get_ref<const std::string &>();
            if(!name.empty() && name.size() <= 80 && result.genre.size() < 256)
                result.genre += (result.genre.empty() ? "" : ", ") + name;
        }
    }
    if(const auto screens = doc.find("screens"); screens != doc.end() && screens->is_object()) {
        if(const auto images = screens->find("screenshots"); images != screens->end() && images->is_array()) {
            for(const auto &item : *images) {
                if(!item.is_string()) continue;
                auto url = media(item.get_ref<const std::string &>());
                if(!url.empty() && std::find(result.screenshots.begin(), result.screenshots.end(), url) == result.screenshots.end())
                    result.screenshots.push_back(std::move(url));
                if(result.screenshots.size() == 6) break;
            }
        }
    }
    return result;
}
}

void DetailsMetadata::Start(std::uint64_t id, pinx::catalog::Language language) {
    Cancel();
    if((id >> 56) != 1) return;
    {
        std::lock_guard lock(mutex_);
        if(stopping_) return;
        pending_ = Request{id, serial_.load(), language};
    }
    if(!thread_.joinable()) thread_ = std::thread(&DetailsMetadata::Run, this);
    wake_.notify_one();
}

void DetailsMetadata::Cancel() {
    std::lock_guard lock(mutex_);
    ++serial_;
    pending_.reset();
    ready_.reset();
}

void DetailsMetadata::Stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        ++serial_;
    }
    wake_.notify_one();
    if(thread_.joinable()) thread_.join();
}

std::optional<DetailMetadataResult> DetailsMetadata::Take() {
    std::lock_guard lock(mutex_);
    auto result = std::move(ready_);
    ready_.reset();
    return result;
}

void DetailsMetadata::Run() {
    struct Cached { std::uint64_t id; pinx::catalog::Language language; GameMetadata metadata; };
    std::deque<Cached> cache;
    Clock::time_point retry_at{};
    while(true) {
        Request request{};
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || pending_.has_value(); });
            if(stopping_) return;
            request = *pending_;
            pending_.reset();
        }
        const auto canceled = [&] { return serial_.load() != request.serial; };
        const auto publish = [&](const DetailMetadataResult &data) {
            std::lock_guard lock(mutex_);
            if(!canceled()) ready_ = data;
        };
        const auto base = Base(request.id);
        DetailMetadataResult data;
        if(const auto meta = pinx::catalog::OfflineGameMetadata(request.id)) data.offline = *meta;
        if(base != request.id)
            if(const auto meta = pinx::catalog::OfflineGameMetadata(base)) Fill(data.offline, *meta);
        if(canceled()) continue;
        const auto existing = std::find_if(cache.begin(), cache.end(), [&](const Cached &item) {
            return item.id == base && item.language == request.language;
        });
        if(existing != cache.end()) {
            data.online = existing->metadata;
            publish(data);
            continue;
        }
        publish(data);
        if(Clock::now() < retry_at) continue;

        char id[17];
        std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(base));
        const auto url = [&](Language language) {
            return std::string("https://api.nlib.cc/nx/") + id + "?lang=" + pinx::catalog::ShortCode(language) + "&fields=name,description,intro,publisher,category,icon,banner,screens";
        };
        pinx::net::HttpOptions options;
        options.verify_tls = true;
        options.timeout_ms = 6500;
        options.connect_timeout_ms = 3500;
        options.body_limit = 192 * 1024;
        options.extra_headers = {"Accept: application/json"};
        options.cancel = canceled;
        auto res = pinx::net::Get(url(request.language), options);
        // Not every game has a text in Spanish.
        if(request.language == Language::Spanish && !canceled() && (res.success ? Parse(res.body, id).description.empty() : res.status_code == 400 || res.status_code == 404)) {
            auto english = pinx::net::Get(url(Language::English), options);
            if(english.success) res = std::move(english);
        }
        if(canceled()) continue;
        if(!res.success && res.status_code != 404) {
            retry_at = Clock::now() + std::chrono::seconds(45);
            continue;
        }
        if(res.success) data.online = Parse(res.body, id);
        data.online.genre = pinx::catalog::LocalGenres(data.online.genre, request.language);  // always comes in English
        if(cache.size() == 32) cache.pop_front();
        cache.push_back({base, request.language, data.online});
        publish(data);
    }
}

}
