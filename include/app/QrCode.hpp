#pragma once

#include <array>
#include <bitset>
#include <optional>
#include <string>

namespace pinx::app {

// A QR code of one size only (version 3, level M): enough for an address of 42 bytes.
struct QrCode {
    static constexpr int kSide = 29;
    std::array<std::bitset<kSide>, kSide> dark;  // [y][x]
};
std::optional<QrCode> MakeQrCode(const std::string &text);  // nothing: it does not fit

}
