#include <app/QrCode.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace pinx::app {
namespace {

constexpr int N = QrCode::kSide, kData = 44, kCheck = 26;
using Grid = std::array<std::bitset<N>, N>;

std::uint8_t Times(std::uint8_t a, std::uint8_t b) {
    int out = 0;
    for(int i = 7; i >= 0; --i) out = (out << 1) ^ ((out >> 7) * 0x11D) ^ (((b >> i) & 1) * a);
    return static_cast<std::uint8_t>(out);
}

// The bytes that let a reader mend what it could not see.
std::vector<std::uint8_t> CheckOf(const std::vector<std::uint8_t> &data) {
    std::vector<std::uint8_t> by(kCheck), rest(kCheck);
    by.back() = 1;
    std::uint8_t root = 1;
    for(int i = 0; i < kCheck; ++i, root = Times(root, 2))
        for(int k = 0; k < kCheck; ++k) by[k] = Times(by[k], root) ^ (k + 1 < kCheck ? by[k + 1] : 0);
    for(const std::uint8_t b : data) {
        const std::uint8_t f = b ^ rest.front();
        rest.erase(rest.begin());
        rest.push_back(0);
        for(int k = 0; k < kCheck; ++k) rest[k] ^= Times(by[k], f);
    }
    return rest;
}

bool Masked(int mask, int x, int y) {
    switch(mask) {
        case 0:  return (x + y) % 2 == 0;
        case 1:  return y % 2 == 0;
        case 2:  return x % 3 == 0;
        case 3:  return (x + y) % 3 == 0;
        case 4:  return (x / 3 + y / 2) % 2 == 0;
        case 5:  return x * y % 2 + x * y % 3 == 0;
        case 6:  return (x * y % 2 + x * y % 3) % 2 == 0;
        default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

// How hard it is to read: long runs, blocks, what looks like a corner, too much of one color.
int Penalty(const Grid &g) {
    int out = 0, dark = 0;
    for(const bool turned : {false, true}) for(int a = 0; a < N; ++a) {
        const auto at = [&](int b) { return b >= 0 && b < N && (turned ? g[b][a] : g[a][b]); };
        for(int b = 0, run = 0; b < N; ++b) {
            run = b > 0 && at(b) == at(b - 1) ? run + 1 : 1;
            if(run == 5) out += 3;
            else if(run > 5) ++out;
            // 1:1:3:1:1 with four light ones before or after.
            if(b + 7 > N || !(at(b) && !at(b + 1) && at(b + 2) && at(b + 3) && at(b + 4) && !at(b + 5) && at(b + 6))) continue;
            bool before = true, after = true;
            for(int k = 1; k <= 4; ++k) { before = before && !at(b - k); after = after && !at(b + 6 + k); }
            out += 40 * (before + after);
        }
    }
    for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x) {
        dark += g[y][x];
        if(x + 1 < N && y + 1 < N && g[y][x] == g[y][x + 1] && g[y][x] == g[y + 1][x] && g[y][x] == g[y + 1][x + 1]) out += 3;
    }
    return out + std::abs(dark * 20 - N * N * 10) / (N * N) * 10;
}

}

std::optional<QrCode> MakeQrCode(const std::string &text) {
    if(text.size() > kData - 2) return std::nullopt;

    // Bytes: the mode, how many they are, and what fills the rest.
    std::vector<bool> bits;
    const auto put = [&](unsigned v, int n) { for(int i = n - 1; i >= 0; --i) bits.push_back((v >> i) & 1); };
    put(4, 4);
    put(static_cast<unsigned>(text.size()), 8);
    for(const char ch : text) put(static_cast<unsigned char>(ch), 8);
    put(0, 4);
    std::vector<std::uint8_t> bytes(bits.size() / 8);
    for(std::size_t i = 0; i < bits.size(); ++i) bytes[i / 8] = static_cast<std::uint8_t>(bytes[i / 8] << 1 | bits[i]);
    for(std::uint8_t fill = 0xEC; bytes.size() < kData; fill ^= 0xEC ^ 0x11) bytes.push_back(fill);
    const auto check = CheckOf(bytes);
    bytes.insert(bytes.end(), check.begin(), check.end());

    Grid g{}, fixed{};
    const auto set = [&](int x, int y, bool on) { g[y][x] = on; fixed[y][x] = true; };
    for(int i = 0; i < N; ++i) { set(6, i, i % 2 == 0); set(i, 6, i % 2 == 0); }
    for(const auto &[cx, cy] : {std::pair{3, 3}, {N - 4, 3}, {3, N - 4}})
        for(int dy = -4; dy <= 4; ++dy) for(int dx = -4; dx <= 4; ++dx) {
            const int x = cx + dx, y = cy + dy, ring = std::max(std::abs(dx), std::abs(dy));
            if(x >= 0 && x < N && y >= 0 && y < N) set(x, y, ring != 2 && ring != 4);
        }
    for(int dy = -2; dy <= 2; ++dy) for(int dx = -2; dx <= 2; ++dx) set(22 + dx, 22 + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
    const auto format = [&](int mask) {
        int rest = mask;  // level M is 00
        for(int i = 0; i < 10; ++i) rest = (rest << 1) ^ ((rest >> 9) * 0x537);
        const int all = (mask << 10 | rest) ^ 0x5412;
        const auto bit = [&](int i) { return ((all >> i) & 1) != 0; };
        for(int i = 0; i < 6; ++i) set(8, i, bit(i));
        set(8, 7, bit(6));
        set(8, 8, bit(7));
        set(7, 8, bit(8));
        for(int i = 9; i < 15; ++i) set(14 - i, 8, bit(i));
        for(int i = 0; i < 8; ++i) set(N - 1 - i, 8, bit(i));
        for(int i = 8; i < 15; ++i) set(8, N - 15 + i, bit(i));
        set(8, N - 8, true);
    };
    format(0);  // keeps its place

    std::size_t next = 0;
    for(int right = N - 1; right >= 1; right -= 2) {
        if(right == 6) right = 5;
        for(int i = 0; i < N; ++i) for(int k = 0; k < 2; ++k) {
            const int x = right - k, y = ((right + 1) & 2) == 0 ? N - 1 - i : i;
            if(fixed[y][x]) continue;
            if(next < bytes.size() * 8) g[y][x] = (bytes[next / 8] >> (7 - next % 8)) & 1;
            ++next;
        }
    }

    const Grid plain = g;
    QrCode best;
    int least = -1;
    for(int mask = 0; mask < 8; ++mask) {
        g = plain;
        for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x) if(!fixed[y][x] && Masked(mask, x, y)) g[y].flip(x);
        format(mask);
        if(const int p = Penalty(g); least < 0 || p < least) { least = p; best.dark = g; }
    }
    return best;
}

}
