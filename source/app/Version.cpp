#include <app/Version.hpp>

#include <algorithm>
#include <cctype>
#include <vector>

namespace pinx::app {
namespace {

struct Parsed {
    std::vector<std::uint64_t> numbers;  // empty: not a version
    std::uint64_t              end = 0;  // "-r2" and "b" are 2
};

bool Digit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }
bool Letter(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }

// A number at |i|, which goes past it. Too long to be one: it stops growing.
std::uint64_t Number(const std::string &s, std::size_t &i) {
    std::uint64_t n = 0;
    for(; i < s.size() && Digit(s[i]); ++i) if(n < 1000000000000000ULL) n = n * 10 + static_cast<std::uint64_t>(s[i] - '0');
    return n;
}

Parsed Parse(const std::string &s) {
    Parsed out;
    std::size_t i = 0;
    // "nxt-3.0.2": the first numbers joined by dots.
    for(; i < s.size(); ++i) {
        if(!Digit(s[i])) continue;
        std::size_t at = i;
        while(at < s.size() && Digit(s[at])) ++at;
        if(at + 1 < s.size() && s[at] == '.' && Digit(s[at + 1])) break;
        i = at;
    }
    if(i >= s.size()) {
        // Without dots, only when there is nothing else: "7", "v3".
        const std::size_t from = !s.empty() && (s[0] == 'v' || s[0] == 'V') ? 1 : 0;
        if(from == s.size() || !std::all_of(s.begin() + static_cast<std::ptrdiff_t>(from), s.end(), Digit)) return out;
        i = from;
    }
    out.numbers.push_back(Number(s, i));
    while(i + 1 < s.size() && s[i] == '.' && Digit(s[i + 1])) { ++i; out.numbers.push_back(Number(s, i)); }
    while(out.numbers.size() > 1 && out.numbers.back() == 0) out.numbers.pop_back();

    if(i >= s.size()) return out;
    if(Letter(s[i]) && (i + 1 == s.size() || !std::isalnum(static_cast<unsigned char>(s[i + 1])))) {
        out.end = static_cast<std::uint64_t>(std::tolower(static_cast<unsigned char>(s[i])) - 'a') + 1;
        return out;
    }
    // "-r2", "-nx1", "-3"
    if(s[i] == '-' || s[i] == '_' || s[i] == ' ') ++i;
    std::size_t letters = 0;
    while(i < s.size() && Letter(s[i]) && letters < 3) { ++i; ++letters; }
    if(i < s.size() && Digit(s[i])) {
        const std::uint64_t n = Number(s, i);
        if(i == s.size()) out.end = n;
    }
    return out;
}

}

bool IsVersion(const std::string &text) { return !Parse(text).numbers.empty(); }

bool IsNewer(const std::string &offered, const std::string &have) {
    const Parsed a = Parse(offered), b = Parse(have);
    if(a.numbers.empty() || b.numbers.empty()) return false;
    if(a.numbers != b.numbers) return a.numbers > b.numbers;
    return a.end > 0 && b.end > 0 && a.end > b.end;
}

std::optional<std::uint64_t> PackageNumber(const std::string &filename, const std::string &version) {
    for(std::size_t i = filename.find('['); i != std::string::npos; i = filename.find('[', i + 1)) {
        std::size_t at = i + 1;
        if(at + 1 >= filename.size() || (filename[at] != 'v' && filename[at] != 'V') || !Digit(filename[at + 1])) continue;
        const std::uint64_t n = Number(filename, ++at);
        if(at < filename.size() && filename[at] == ']') return n;
    }
    // Smaller ones may be anything: the third update, or version 3 of a port.
    if(version.empty() || !std::all_of(version.begin(), version.end(), Digit)) return std::nullopt;
    std::size_t i = 0;
    const std::uint64_t n = Number(version, i);
    if(n == 0 || n >= 65536) return n;
    return std::nullopt;
}

}
