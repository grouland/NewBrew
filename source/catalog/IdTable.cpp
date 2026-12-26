#include <catalog/IdTable.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>

namespace pinx::catalog {
namespace {

constexpr std::size_t kId = 16;

}

std::uint64_t ReadId(std::string_view text) {
    if(text.size() != kId) return 0;
    std::uint64_t id = 0;
    const char *end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, id, 16);
    return result.ec == std::errc{} && result.ptr == end ? id : 0;
}

IdTable::IdTable(const char *path) {
    std::FILE *f = std::fopen(path, "rb");
    if(f == nullptr) return;
    std::setvbuf(f, nullptr, _IONBF, 0);  // straight to |text_|
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::rewind(f);
    if(size > 0) {
        text_.resize(static_cast<std::size_t>(size));
        text_.resize(std::fread(text_.data(), 1, text_.size(), f));
    }
    std::fclose(f);

    rows_.reserve(text_.size() / 100);
    const std::string_view all = text_;
    for(std::size_t at = 0; at < all.size();) {
        const std::size_t end = std::min(all.find('\n', at), all.size());
        if(end - at > kId && all[at + kId] == '\t')
            if(const auto id = ReadId(all.substr(at, kId))) rows_.push_back({id, static_cast<std::uint32_t>(at)});
        at = end + 1;
    }
    const auto by_id = [](const Row &a, const Row &b) { return a.id < b.id; };
    if(!std::is_sorted(rows_.begin(), rows_.end(), by_id)) std::stable_sort(rows_.begin(), rows_.end(), by_id);
}

std::string_view IdTable::Find(std::uint64_t id) const {
    const auto row = std::lower_bound(rows_.begin(), rows_.end(), id, [](const Row &r, std::uint64_t wanted) { return r.id < wanted; });
    if(row == rows_.end() || row->id != id) return {};
    std::string_view line = std::string_view(text_).substr(row->at + kId + 1);
    line = line.substr(0, line.find('\n'));
    if(line.ends_with('\r')) line.remove_suffix(1);
    return line;
}

}
