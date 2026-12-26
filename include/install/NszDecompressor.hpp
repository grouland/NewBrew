#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include <install/Pipeline.hpp>

namespace pinx::install {

static constexpr std::uint64_t kNczSectionMagic = 0x4E544345535A434EULL;
static constexpr std::uint64_t kNczBlockMagic   = 0x4B434F4C425A434EULL;
static constexpr std::size_t   kNczModernPrefix  = 0x4000;
static constexpr std::size_t   kNczLegacyPrefix  = 0xC00;

struct NczSectionEntry {
    std::uint64_t offset;
    std::uint64_t size;
    std::uint64_t crypto_type;
    std::uint8_t  padding[8];
    std::uint8_t  crypto_key[16];
    std::uint8_t  crypto_counter[16];
};

using NczWrite = std::function<bool(const std::uint8_t *, std::size_t)>;

struct NczOptions {
    std::function<bool()> stop = {};
    std::function<void(std::uint64_t done, std::uint64_t total)> progress = {};  // of the packed file
    std::vector<NczSectionEntry> *sections = nullptr;  // receives how each part of it is encrypted
    bool *blocks = nullptr;  // receives whether it is in blocks: only then it can go on later
    // Bytes of the NCA that are already in place. |begin| is told, before anything is
    // written, where it will really start: there, or 0 when it cannot go on.
    std::uint64_t from = 0;
    std::function<bool(std::uint64_t from)> begin = {};
};

// Rebuilds the original NCA, byte by byte. Needs no console key.
bool DecompressNcz(const RangeReader &reader, std::uint64_t entry_offset, std::uint64_t entry_size,
                   const NczWrite &write, const NczOptions &options = {});

}
