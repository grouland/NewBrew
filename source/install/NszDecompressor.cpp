#include <install/NszDecompressor.hpp>
#include <install/NcaStructs.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>

#include <switch.h>

#if __has_include(<zstd.h>)
#define PINX_HAS_ZSTD 1
#include <zstd.h>
#else
#define PINX_HAS_ZSTD 0
#endif

namespace pinx::install {

struct NczSectionHeader {
    std::uint64_t magic;
    std::uint64_t section_count;
};

struct NczBlockHeader {
    std::uint64_t magic;
    std::uint8_t  version;
    std::uint8_t  type;
    std::uint8_t  padding;
    std::uint8_t  block_size_exponent;
    std::uint32_t total_blocks;
    std::uint64_t decompressed_size;
};

static_assert(sizeof(NczSectionEntry) == 64, "NczSectionEntry must be 64 bytes");
static_assert(sizeof(NczBlockHeader)  == 24, "NczBlockHeader must be 24 bytes");

static constexpr std::uint64_t kMaxNczSections = 200'000;
static constexpr std::uint64_t kReadAhead      = 64 * 1024;

using SequentialWriteCallback = std::function<bool(const std::uint8_t *, std::size_t)>;

struct NczCryptoState {
    std::vector<NczSectionEntry> sections;
    const NczSectionEntry *current = nullptr;
    std::uint64_t current_end = 0;
    Aes128CtrContext ctr_ctx{};
    bool ctr_active = false;

    void SetupForOffset(std::uint64_t nca_offset) {
        current = nullptr;
        ctr_active = false;
        for(const auto &s : sections) {
            if(nca_offset >= s.offset && nca_offset < s.offset + s.size) {
                current = &s;
                current_end = s.offset + s.size;
                if(s.crypto_type >= 3) {
                    std::uint8_t counter[16];
                    std::memcpy(counter, s.crypto_counter, 8);
                    const std::uint64_t ctr_val = __builtin_bswap64(nca_offset >> 4);
                    std::memcpy(counter + 8, &ctr_val, 8);
                    aes128CtrContextCreate(&ctr_ctx, s.crypto_key, counter);
                    ctr_active = true;
                }
                break;
            }
        }
    }
};

static bool ReEncryptAndWrite(const SequentialWriteCallback &write_cb,
                               std::uint8_t *data, std::size_t size,
                               std::uint64_t &nca_offset, NczCryptoState &crypto) {
    std::size_t pos = 0;
    while(pos < size) {
        if(!crypto.current || nca_offset >= crypto.current_end) {
            crypto.SetupForOffset(nca_offset);
        }
        std::size_t chunk = size - pos;
        if(crypto.current) {
            const std::uint64_t rem = crypto.current_end - nca_offset;
            chunk = static_cast<std::size_t>(std::min<std::uint64_t>(chunk, rem));
        } else {
            // Between sections nothing is encrypted, but only until the next one.
            for(const auto &s : crypto.sections)
                if(s.offset > nca_offset) chunk = static_cast<std::size_t>(std::min<std::uint64_t>(chunk, s.offset - nca_offset));
        }
        if(crypto.ctr_active && chunk > 0) {
            aes128CtrCrypt(&crypto.ctr_ctx, data + pos, data + pos, chunk);
        }
        if(!write_cb(data + pos, chunk)) return false;
        pos += chunk;
        nca_offset += chunk;
    }
    return true;
}

#if PINX_HAS_ZSTD

bool DecompressNcz(const RangeReader &reader, std::uint64_t entry_offset, std::uint64_t entry_size,
                   const NczWrite &write, const NczOptions &options) {
    const auto &progress_callback = options.progress;
    const auto &stop_callback     = options.stop;

    const std::size_t max_prefix = static_cast<std::size_t>(
        std::min<std::uint64_t>(kNczModernPrefix, entry_size));
    std::vector<std::uint8_t> prefix_buf(max_prefix);

    // The tables come right after the prefix: one request brings most of them.
    std::vector<std::uint8_t> ahead(static_cast<std::size_t>(std::min<std::uint64_t>(kReadAhead, entry_size)));
    std::size_t have = 0;
    if(!reader(entry_offset, ahead.size(), [&](const void *d, std::size_t n) -> bool {
        n = std::min(n, ahead.size() - have);
        std::memcpy(ahead.data() + have, d, n);
        have += n;
        return true;
    }) || have != ahead.size()) return false;

    auto ReadExact = [&](std::uint64_t abs_offset, std::size_t size, void *out) -> bool {
        const std::uint64_t from = abs_offset - entry_offset;
        if(from + size > entry_size) return false;
        if(from + size <= ahead.size()) { std::memcpy(out, ahead.data() + from, size); return true; }
        auto *dst = static_cast<std::uint8_t *>(out);
        std::size_t got = 0;
        const bool ok = reader(abs_offset, static_cast<std::uint64_t>(size),
            [&](const void *d, std::size_t n) -> bool {
                n = std::min(n, size - got);
                std::memcpy(dst + got, d, n);
                got += n;
                return true;
            });
        return ok && (got == size);
    };

    if(!ReadExact(entry_offset, max_prefix, prefix_buf.data())) return false;

    std::size_t ncz_hdr_off = 0, prefix_size = 0;
    NczSectionHeader sec_hdr{};
    for(const std::size_t cand : {kNczModernPrefix, kNczLegacyPrefix}) {
        if(cand + sizeof(NczSectionHeader) > entry_size) continue;
        if(cand + sizeof(NczSectionHeader) <= max_prefix) {
            std::memcpy(&sec_hdr, prefix_buf.data() + cand, sizeof(sec_hdr));
        } else {
            if(!ReadExact(entry_offset + cand, sizeof(sec_hdr), &sec_hdr)) continue;
        }
        if(sec_hdr.magic == kNczSectionMagic && sec_hdr.section_count > 0 &&
           sec_hdr.section_count <= kMaxNczSections) {
            ncz_hdr_off = cand;
            prefix_size = cand;
            break;
        }
    }
    if(ncz_hdr_off == 0 || prefix_size < kNcaHeaderSize) return false;

    NczCryptoState crypto;
    crypto.sections.resize(static_cast<std::size_t>(sec_hdr.section_count));
    {
        const std::size_t sz = sizeof(NczSectionEntry) * crypto.sections.size();
        const std::uint64_t off = entry_offset + ncz_hdr_off + sizeof(NczSectionHeader);
        if(!ReadExact(off, sz, crypto.sections.data())) return false;
        if(options.sections) *options.sections = crypto.sections;
    }

    const std::uint64_t sections_end_off =
        static_cast<std::uint64_t>(ncz_hdr_off) + sizeof(NczSectionHeader) +
        static_cast<std::uint64_t>(sec_hdr.section_count) * sizeof(NczSectionEntry);
    const std::uint64_t blk_hdr_abs = entry_offset + sections_end_off;

    NczBlockHeader blk_hdr{};
    bool have_blk_hdr = false;
    if(sections_end_off + sizeof(NczBlockHeader) <= entry_size) {
        have_blk_hdr = ReadExact(blk_hdr_abs, sizeof(NczBlockHeader), &blk_hdr);
    }

    const std::uint32_t kMaxBlocks =
        static_cast<std::uint32_t>(std::min<std::uint64_t>(entry_size / 4 + 1, 1'000'000));
    const bool is_block_based = have_blk_hdr
                                && (blk_hdr.magic == kNczBlockMagic)
                                && (blk_hdr.total_blocks > 0)
                                && (blk_hdr.total_blocks <= kMaxBlocks)
                                && (blk_hdr.block_size_exponent >= 14)
                                && (blk_hdr.block_size_exponent <= 24);

    if(options.blocks) *options.blocks = is_block_based;
    prefix_buf.resize(prefix_size);
    // Only at the start of a block can it go on; a single stream has to be read again.
    std::uint32_t first_blk = 0;
    if(is_block_based && options.from >= prefix_size) {
        const std::uint64_t past = options.from - prefix_size, block = 1ull << blk_hdr.block_size_exponent;
        if(past % block == 0 && past / block < blk_hdr.total_blocks) first_blk = static_cast<std::uint32_t>(past / block);
    }
    const std::uint64_t from = first_blk > 0 ? options.from : 0;
    if(options.begin && !options.begin(from)) return false;
    bool ok = from > 0 || write(prefix_buf.data(), prefix_size);
    std::uint64_t nca_write_offset = std::max<std::uint64_t>(from, prefix_size);
    if(progress_callback) progress_callback(0, entry_size);

    if(is_block_based) {
        const std::uint64_t sizes_abs = blk_hdr_abs + sizeof(NczBlockHeader);
        std::vector<std::uint32_t> blk_sizes(blk_hdr.total_blocks);
        if(ok && !ReadExact(sizes_abs, sizeof(std::uint32_t) * blk_hdr.total_blocks,
                             blk_sizes.data())) {
            ok = false;
        }
        if(ok) {
            const std::uint32_t block_sz = 1u << blk_hdr.block_size_exponent;
            std::uint64_t blk_data_abs =
                sizes_abs + static_cast<std::uint64_t>(blk_hdr.total_blocks) * sizeof(std::uint32_t);
            for(std::uint32_t i = 0; i < first_blk; i++) blk_data_abs += blk_sizes[i];
            if(blk_data_abs > entry_offset + entry_size) return false;
            const std::uint64_t body_size = (entry_offset + entry_size) - blk_data_abs;

            std::vector<std::uint8_t> block_accum;
            block_accum.reserve(block_sz);
            auto dec_buf = std::make_unique<std::uint8_t[]>(block_sz);
            std::uint32_t cur_blk = first_blk;
            std::uint64_t body_received = 0;

            const bool rd_ok = reader(blk_data_abs, body_size,
                [&](const void *d, std::size_t n) -> bool {
                    if(!ok) return false;
                    if(cur_blk >= blk_hdr.total_blocks) return true;
                    if(stop_callback && stop_callback()) { ok = false; return false; }

                    const std::uint8_t *src = static_cast<const std::uint8_t*>(d);
                    std::size_t remaining = n;
                    body_received += n;

                    while(ok && remaining > 0 && cur_blk < blk_hdr.total_blocks) {
                        if(blk_sizes[cur_blk] > block_sz) { ok = false; break; }
                        const std::uint32_t need =
                            blk_sizes[cur_blk] - static_cast<std::uint32_t>(block_accum.size());
                        const std::size_t take = std::min<std::size_t>(remaining, need);
                        block_accum.insert(block_accum.end(), src, src + take);
                        src += take;
                        remaining -= take;
                        if(static_cast<std::uint32_t>(block_accum.size()) < blk_sizes[cur_blk])
                            break;

                        const std::uint32_t comp_sz = blk_sizes[cur_blk];
                        std::uint64_t exp_dec = block_sz;
                        if(cur_blk == blk_hdr.total_blocks - 1) {
                            const std::uint64_t rem = blk_hdr.decompressed_size % block_sz;
                            if(rem != 0) exp_dec = rem;
                        }
                        std::size_t dec_sz = exp_dec;
                        if(comp_sz < exp_dec) {
                            const std::size_t res = ZSTD_decompress(
                                dec_buf.get(), exp_dec, block_accum.data(), comp_sz);
                            if(ZSTD_isError(res)) { ok = false; break; }
                            dec_sz = res;
                        } else {
                            dec_sz = std::min<std::size_t>(comp_sz, exp_dec);
                            std::memcpy(dec_buf.get(), block_accum.data(), dec_sz);
                        }
                        ok = ReEncryptAndWrite(write, dec_buf.get(), dec_sz, nca_write_offset, crypto);
                        block_accum.clear();
                        cur_blk++;
                        if(progress_callback) {
                            const std::uint64_t done = std::min(
                                blk_data_abs - entry_offset + body_received, entry_size);
                            progress_callback(done, entry_size);
                        }
                    }
                    return ok;
                });
            ok = ok && rd_ok && (cur_blk == blk_hdr.total_blocks);
        }
    } else {
        const std::uint64_t stream_abs  = entry_offset + sections_end_off;
        const std::uint64_t stream_size = (entry_offset + entry_size) - stream_abs;
        ZSTD_DStream *dstream = ZSTD_createDStream();
        if(!dstream) {
            ok = false;
        } else {
            ZSTD_initDStream(dstream);
            const std::size_t out_sz = std::max<std::size_t>(ZSTD_DStreamOutSize(), 1024 * 1024);
            auto out_buf = std::make_unique<std::uint8_t[]>(out_sz);
            bool frame_done = false;
            std::uint64_t stream_received = 0;
            const bool rd_ok = reader(stream_abs, stream_size,
                [&](const void *d, std::size_t n) -> bool {
                    if(!ok) return false;
                    if(frame_done) return true;
                    if(stop_callback && stop_callback()) { ok = false; return false; }
                    ZSTD_inBuffer in_b = {d, n, 0};
                    // A full output may leave more inside the decoder, also with the input over.
                    bool full = false;
                    while(ok && !frame_done && (in_b.pos < in_b.size || full)) {
                        ZSTD_outBuffer out_b = {out_buf.get(), out_sz, 0};
                        const std::size_t ret = ZSTD_decompressStream(dstream, &out_b, &in_b);
                        if(out_b.pos > 0) {
                            ok = ReEncryptAndWrite(write, out_buf.get(), out_b.pos, nca_write_offset, crypto);
                        }
                        if(ZSTD_isError(ret)) { ok = false; }
                        if(ret == 0) frame_done = true;
                        full = out_b.pos == out_b.size;
                    }
                    stream_received += n;
                    if(progress_callback) {
                        const std::uint64_t done = std::min(
                            sections_end_off + stream_received, entry_size);
                        progress_callback(done, entry_size);
                    }
                    return ok;
                });
            ZSTD_freeDStream(dstream);
            ok = ok && rd_ok;
        }
    }
    return ok;
}

#else

bool DecompressNcz(const RangeReader &, std::uint64_t, std::uint64_t, const NczWrite &, const NczOptions &) {
    return false;
}

#endif

}
