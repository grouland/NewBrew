// switch.h first: it wraps the libnx C headers in extern "C", and ncm_types.h
// (pulled in transitively below) includes crypto/sha256.h without that guard —
// so anything reaching sha256.h before switch.h gets C++-mangled symbols.
#include <switch.h>

#include <install/StreamInstallEngine.hpp>
#include <install/ContentMeta.hpp>
#include <install/CryptoUtils.hpp>
#include <install/NcaStructs.hpp>
#include <install/NcmWrapper.hpp>
#include <install/NszDecompressor.hpp>
#include <install/PortUnpacker.hpp>
#include <download/FsGuard.hpp>
#include <net/HttpClient.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <sys/stat.h>

namespace pinx::install {
namespace {

constexpr std::size_t   kPrefetchSize    = 65536;
constexpr std::size_t   kNcmWriteSize    = 1024 * 1024;
constexpr int           kMaxRetries      = 3;
constexpr int           kRetryBaseMs     = 1500;
constexpr std::uint64_t kFreeSpaceMargin = 64ull * 1024 * 1024;

// What a package may say about itself, so that a broken one cannot ask for all the memory.
constexpr std::uint64_t kMaxTableSize  = 32ull * 1024 * 1024;
constexpr std::uint64_t kMaxTicketSize = 256 * 1024;

// A zero reading means the query failed and is not treated as a full storage.
bool HasFreeSpaceFor(NcmStorageId storage_id, std::uint64_t bytes, InstallResult &result) {
    const bool card = storage_id == NcmStorageId_SdCard;
    s64 console = 0;
    if(!card && R_FAILED(nsGetFreeSpaceSize(storage_id, &console))) console = 0;
    const std::uint64_t freeb = card ? download::FreeBytes("sdmc:/") : static_cast<std::uint64_t>(std::max<s64>(0, console));
    if(freeb == 0 || freeb >= bytes + kFreeSpaceMargin) return true;

    result.no_space = true;
    result.error_message = std::string("Not enough free space ") + (card ? "on the SD card" : "in the system memory") + " (need " +
                std::to_string((bytes + kFreeSpaceMargin) / (1024 * 1024)) + " MB, have " +
                std::to_string(freeb / (1024 * 1024)) + " MB)";
    return false;
}

// Same contract as HttpStreamRange, also for a package that is on the SD card.
net::StreamResult StreamRange(const std::string &url, std::uint64_t offset, std::uint64_t size,
                              const std::function<bool(const void *, std::size_t)> &write_fn,
                              const net::HttpOptions &opts) {
    if(size == 0) {  // for HttpStreamRange it would be everything from there on
        net::StreamResult nothing;
        nothing.success = true;
        return nothing;
    }
    if(url.rfind("sdmc:/", 0) != 0) return net::HttpStreamRange(url, offset, size, write_fn, opts);

    net::StreamResult r;
    std::FILE *f = std::fopen(url.c_str(), "rb");
    if(!f) { r.error = "cannot open the file"; return r; }
    if(std::fseek(f, static_cast<long>(offset), SEEK_SET) != 0) r.error = "cannot read the file";
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(std::min<std::uint64_t>(size, 256 * 1024)));
    while(r.error.empty() && r.bytes < size) {
        if(opts.cancel && opts.cancel()) { r.error = "canceled"; break; }
        const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(size - r.bytes, buf.size()));
        const std::size_t n    = std::fread(buf.data(), 1, want, f);
        if(n > 0 && !write_fn(buf.data(), n)) { r.error = "write callback aborted"; break; }
        r.bytes += n;
        if(n < want) { if(std::ferror(f)) r.error = "cannot read the file"; break; }
    }
    std::fclose(f);
    r.success = r.error.empty();
    return r;
}

// Between tries. The user may cancel, or close the app, in the meantime.
void WaitRetry(int attempt, const std::function<bool()> &stop_cb) {
    for(int ms = kRetryBaseMs * (1 << attempt); ms > 0 && !(stop_cb && stop_cb()); ms -= 100)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

struct RemoteEntry {
    std::string   name;
    std::uint64_t offset;
    std::uint64_t size;
};

template<typename Fn>
net::StreamResult WithRetry(Fn fn, std::function<bool()> stop_cb) {
    net::StreamResult r;
    for(int attempt = 0; attempt <= kMaxRetries; attempt++) {
        if(stop_cb && stop_cb()) { r.error = "canceled"; return r; }
        r = fn();
        if(r.success) return r;
        if(attempt < kMaxRetries) {
            WaitRetry(attempt, stop_cb);
        }
    }
    return r;
}

NczRangeReader MakeHttpRangeReader(const StreamInstallRequest &req,
                                    std::function<bool()> stop_cb) {
    return [req, stop_cb](std::uint64_t offset, std::uint64_t size,
                          std::function<bool(const void *, std::size_t)> write_fn) -> bool {
        net::HttpOptions opts = req.http_opts;
        opts.cancel = stop_cb;
        // What was delivered has already been used: a retry goes on from there.
        std::uint64_t got = 0;
        bool refused = false;
        for(int attempt = 0; attempt <= kMaxRetries; attempt++) {
            if(stop_cb && stop_cb()) return false;
            const std::uint64_t before = got;
            StreamRange(req.url, offset + got, size - got, [&](const void *d, std::size_t n) -> bool {
                n = static_cast<std::size_t>(std::min<std::uint64_t>(n, size - got));
                if(n > 0 && !write_fn(d, n)) { refused = true; return false; }
                got += n;
                return true;
            }, opts);
            if(got == size) return true;
            if(refused) return false;
            if(got > before) attempt = 0;  // it moved: this is a new problem
            if(attempt < kMaxRetries) {
                WaitRetry(attempt, stop_cb);
            }
        }
        return false;
    };
}

bool RangeRead(const StreamInstallRequest &req, std::uint64_t offset, std::uint64_t size,
               std::vector<std::uint8_t> &out, std::string *out_error = nullptr) {
    const auto r = WithRetry([&]() -> net::StreamResult {
        out.assign(static_cast<std::size_t>(size), 0);
        std::size_t received = 0;
        net::StreamResult sr = StreamRange(
            req.url, offset, size,
            [&](const void *d, std::size_t n) -> bool {
                n = std::min(n, static_cast<std::size_t>(size) - received);
                std::memcpy(out.data() + received, d, n);
                received += n;
                return true;
            }, req.http_opts);
        if(sr.success && received != static_cast<std::size_t>(size)) {
            sr.success = false;
            sr.error   = "short read";
        }
        return sr;
    }, req.http_opts.cancel);
    if(!r.success && out_error) *out_error = r.error;
    return r.success;
}

// Packages name their NCAs after the content ID in hex, but nothing fixes the
// case: repacks use upper, lower or mixed. Parsing to the binary ID makes every
// lookup case-agnostic by construction instead of relying on string compares. The
// tickets and the notes (.tik, .cert, .xml) may also begin with 32 digits.
bool ParseNcaId(const std::string &name, NcmContentId &out) {
    if(name.size() < 36) return false;
    std::string ext = name.substr(name.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
    if(ext != ".nca" && ext != ".ncz") return false;
    for(std::size_t i = 0; i < 32; i++) {
        if(!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    }
    out = NcaIdFromString(name.substr(0, 32));
    return true;
}

bool IsNczName(const std::string &name) {
    if(name.size() < 4) return false;
    std::string ext = name.substr(name.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
    return ext == ".ncz";
}

// A name of the table of a package, which may point anywhere.
bool TableName(const char *table, std::size_t size, std::size_t at, std::string &out) {
    if(at >= size) return false;
    out.assign(table + at, strnlen(table + at, size - at));
    return true;
}

bool ResolvePfs0Entries(const StreamInstallRequest &req,
                         std::vector<RemoteEntry> &out_entries,
                         std::string &out_error) {
    std::vector<std::uint8_t> buf(kPrefetchSize, 0);
    std::size_t recv = 0;
    const net::StreamResult initial = StreamRange(req.url, 0, kPrefetchSize,
        [&](const void *d, std::size_t n) -> bool {
            n = std::min(n, kPrefetchSize - recv);
            std::memcpy(buf.data() + recv, d, n);
            recv += n;
            return true;
        }, req.http_opts);
    if(!initial.success) {
        out_error = "Failed to fetch NSP header: " + initial.error;
        return false;
    }

    if(recv < sizeof(Pfs0Header)) { out_error = "File too small to be a valid NSP"; return false; }

    Pfs0Header header;  // a copy: |buf| may move below
    std::memcpy(&header, buf.data(), sizeof(header));
    const auto *hdr = &header;
    if(hdr->magic != kMagicPfs0 || hdr->file_count == 0) {
        out_error = "Not a valid NSP (bad PFS0 magic)";
        return false;
    }

    const std::size_t entry_bytes  = static_cast<std::size_t>(hdr->file_count) * sizeof(Pfs0FileEntry);
    const std::size_t string_bytes = hdr->string_table_size;
    const std::size_t header_total = sizeof(Pfs0Header) + entry_bytes + string_bytes;

    if(header_total > kMaxTableSize) { out_error = "Not a valid NSP (its table is too large)"; return false; }

    if(header_total > recv) {
        buf.resize(header_total);
        std::size_t extra = recv;
        const net::StreamResult r = StreamRange(
            req.url, recv, header_total - recv,
            [&](const void *d, std::size_t n) -> bool {
                n = std::min(n, header_total - extra);
                std::memcpy(buf.data() + extra, d, n);
                extra += n;
                return true;
            }, req.http_opts);
        if(!r.success) { out_error = "Failed to fetch complete PFS0 table: " + r.error; return false; }
    }

    const std::uint64_t data_start = static_cast<std::uint64_t>(header_total);
    const auto *entries = reinterpret_cast<const Pfs0FileEntry *>(buf.data() + sizeof(Pfs0Header));
    const char *str_tbl = reinterpret_cast<const char *>(buf.data() + sizeof(Pfs0Header) + entry_bytes);

    out_entries.reserve(hdr->file_count);
    for(std::uint32_t i = 0; i < hdr->file_count; i++) {
        RemoteEntry e;
        if(!TableName(str_tbl, string_bytes, entries[i].string_table_offset, e.name)) {
            out_error = "damaged file table";
            return false;
        }
        e.offset = data_start + entries[i].data_offset;
        e.size   = entries[i].file_size;
        out_entries.push_back(std::move(e));
    }
    return true;
}

bool ParseHfs0Block(const std::uint8_t *data, std::size_t data_size,
                     std::uint64_t hfs0_abs_offset,
                     std::vector<RemoteEntry> &out_entries,
                     std::string &out_error) {
    if(data_size < sizeof(Hfs0Header)) { out_error = "HFS0 buffer too small"; return false; }
    const auto *hdr = reinterpret_cast<const Hfs0Header *>(data);
    if(hdr->magic != kMagicHfs0) { out_error = "Bad HFS0 magic"; return false; }

    const std::size_t entry_bytes  = static_cast<std::size_t>(hdr->file_count) * sizeof(Hfs0FileEntry);
    const std::size_t string_bytes = hdr->string_table_size;
    const std::size_t header_total = sizeof(Hfs0Header) + entry_bytes + string_bytes;
    if(data_size < header_total) { out_error = "HFS0 buffer truncated"; return false; }

    const std::uint64_t data_region = hfs0_abs_offset + header_total;
    const auto *entries = reinterpret_cast<const Hfs0FileEntry *>(data + sizeof(Hfs0Header));
    const char *str_tbl = reinterpret_cast<const char *>(data + sizeof(Hfs0Header) + entry_bytes);

    out_entries.reserve(hdr->file_count);
    for(std::uint32_t i = 0; i < hdr->file_count; i++) {
        RemoteEntry e;
        if(!TableName(str_tbl, string_bytes, entries[i].string_table_offset, e.name)) {
            out_error = "damaged file table";
            return false;
        }
        e.offset = data_region + entries[i].data_offset;
        e.size   = entries[i].file_size;
        out_entries.push_back(std::move(e));
    }
    return true;
}

bool ResolveXciEntries(const StreamInstallRequest &req,
                        std::vector<RemoteEntry> &out_entries,
                        std::string &out_error) {
    std::vector<std::uint8_t> xci_hdr_buf;
    if(!RangeRead(req, 0, sizeof(XciHeaderFields), xci_hdr_buf, &out_error)) {
        out_error = "Failed to fetch XCI header: " + out_error;
        return false;
    }

    const auto *xci = reinterpret_cast<const XciHeaderFields *>(xci_hdr_buf.data());
    if(xci->magic != kMagicXci) {
        out_error = "Not a valid XCI (bad HEAD magic)";
        return false;
    }

    const std::uint64_t root_hfs0_abs = xci->hfs0_offset;

    std::vector<std::uint8_t> root_hdr_buf;
    if(!RangeRead(req, root_hfs0_abs, kPrefetchSize, root_hdr_buf, &out_error)) {
        out_error = "Failed to fetch XCI root HFS0: " + out_error;
        return false;
    }

    std::vector<RemoteEntry> root_partitions;
    {
        std::string err;
        if(!ParseHfs0Block(root_hdr_buf.data(), root_hdr_buf.size(),
                            root_hfs0_abs, root_partitions, err)) {
            out_error = "XCI root HFS0: " + err;
            return false;
        }
    }

    const RemoteEntry *secure_entry = nullptr;
    for(const auto &p : root_partitions) {
        std::string lower = p.name;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        if(lower == "secure") { secure_entry = &p; break; }
    }
    if(!secure_entry) { out_error = "XCI has no 'secure' partition"; return false; }

    std::vector<std::uint8_t> sec_hdr_buf;
    if(!RangeRead(req, secure_entry->offset, kPrefetchSize, sec_hdr_buf, &out_error)) {
        out_error = "Failed to fetch XCI secure partition: " + out_error;
        return false;
    }

    if(sec_hdr_buf.size() >= sizeof(Hfs0Header)) {
        const auto *shdr = reinterpret_cast<const Hfs0Header *>(sec_hdr_buf.data());
        if(shdr->magic == kMagicHfs0) {
            const std::size_t need = sizeof(Hfs0Header)
                + static_cast<std::size_t>(shdr->file_count) * sizeof(Hfs0FileEntry)
                + shdr->string_table_size;
            if(need > kMaxTableSize) { out_error = "Not a valid XCI (its table is too large)"; return false; }
            if(need > sec_hdr_buf.size()) {
                if(!RangeRead(req, secure_entry->offset, need, sec_hdr_buf, &out_error)) {
                    out_error = "Failed to fetch complete XCI secure HFS0 table: " + out_error;
                    return false;
                }
            }
        }
    }

    std::string err;
    if(!ParseHfs0Block(sec_hdr_buf.data(), sec_hdr_buf.size(),
                        secure_entry->offset, out_entries, err)) {
        out_error = "XCI secure HFS0: " + err;
        return false;
    }
    return true;
}

bool StreamPlainNcaToStorage(const StreamInstallRequest &req,
                              std::function<bool()> stop_cb,
                              std::uint64_t nca_offset,
                              std::uint64_t nca_file_size,
                              ContentStorage &storage,
                              const NcmContentId &nca_id,
                              const HeaderKey *header_key,
                              ProgressCallback &progress,
                              std::uint32_t nca_index,
                              std::uint32_t nca_count,
                              const std::string &nca_name) {
    if(nca_file_size < kNcaHeaderSize) return false;

    // An NCA's content ID is the first 16 bytes of the SHA-256 of the original
    // file, so hash the bytes as they stream in and confirm the match before
    // registering. This is fed from the unmodified header and body, not from
    // what lands in the placeholder (the header may be normalized below).
    Sha256Context sha{};
    sha256ContextCreate(&sha);

    std::vector<std::uint8_t> head, block;
    head.reserve(kNcaHeaderSize);
    block.reserve(kNcmWriteSize);
    std::uint64_t nca_size = nca_file_size, written = 0;

    auto start = [&]() -> bool {
        sha256ContextUpdate(&sha, head.data(), head.size());
        if(header_key) {
            NcaHeader dec{};
            std::memcpy(&dec, head.data(), sizeof(dec));
            DecryptNcaHeader(&dec, kNcaHeaderSize, *header_key);
            if(dec.magic == kMagicNca3 && dec.nca_size >= kNcaHeaderSize && dec.nca_size <= nca_file_size) nca_size = dec.nca_size;
            if(dec.distribution != 0) {
                dec.distribution = 0;
                EncryptNcaHeader(&dec, kNcaHeaderSize, *header_key);
                std::memcpy(head.data(), &dec, kNcaHeaderSize);
            }
        }
        // Delete() first, not just DeletePlaceholder(): if this content ID was
        // already fully registered by an earlier attempt (possibly corrupt or
        // incomplete), leaving it registered makes Register() below a silent no-op
        // against stale data instead of writing the fresh bytes.
        storage.Delete(nca_id);
        storage.DeletePlaceholder(nca_id);
        if(!storage.CreatePlaceholder(nca_id, nca_size) || !storage.WritePlaceholder(nca_id, 0, head.data(), head.size())) return false;
        written = head.size();
        return true;
    };
    auto flush = [&]() -> bool {
        if(block.empty()) return true;
        sha256ContextUpdate(&sha, block.data(), block.size());
        if(!storage.WritePlaceholder(nca_id, written, block.data(), block.size())) return false;
        written += block.size();
        block.clear();
        if(progress) progress(InstallProgress{written, nca_size, nca_name, nca_index, nca_count, false});
        return true;
    };
    // One request for all of it, which goes on from where it stopped if the connection drops.
    const bool ok = MakeHttpRangeReader(req, stop_cb)(nca_offset, nca_file_size, [&](const void *d, std::size_t n) -> bool {
        const auto *src = static_cast<const std::uint8_t *>(d);
        if(head.size() < kNcaHeaderSize) {
            const std::size_t take = std::min<std::size_t>(kNcaHeaderSize - head.size(), n);
            head.insert(head.end(), src, src + take);
            src += take;
            n -= take;
            if(head.size() < kNcaHeaderSize) return true;
            if(!start()) return false;
        }
        // Past the size in its header there may be padding of the package.
        n = static_cast<std::size_t>(std::min<std::uint64_t>(n, nca_size - written - block.size()));
        while(n > 0) {
            const std::size_t take = std::min(kNcmWriteSize - block.size(), n);
            block.insert(block.end(), src, src + take);
            src += take;
            n -= take;
            if(block.size() == kNcmWriteSize && !flush()) return false;
        }
        return true;
    }) && flush();

    if(!ok || written != nca_size) { storage.DeletePlaceholder(nca_id); return false; }

    std::uint8_t digest[SHA256_HASH_SIZE]{};
    sha256ContextGetHash(&sha, digest);
    if(std::memcmp(digest, &nca_id, sizeof(nca_id)) != 0) {
        storage.DeletePlaceholder(nca_id);
        return false;
    }

    // A duplicate-registration failure (stale content still registered under
    // this ID) leaves the OLD bytes as what actually launches while this
    // function reports success. The Delete() above should prevent it, but a
    // failed Register() must still fail the NCA so the cleanup path runs.
    if(!storage.Register(nca_id, nca_id)) {
        storage.DeletePlaceholder(nca_id);
        return false;
    }
    storage.DeletePlaceholder(nca_id);
    if(progress) progress(InstallProgress{nca_size, nca_size, nca_name, nca_index, nca_count, false});
    return true;
}

InstallResult InstallRemoteEntries(const StreamInstallRequest &req,
                                    const std::vector<RemoteEntry> &entries,
                                    ProgressCallback progress,
                                    std::function<bool()> stop_callback) {
    InstallResult result;

    HeaderKey header_key{};
    const bool have_hk = DeriveHeaderKey(header_key);
    const HeaderKey *hk = have_hk ? &header_key : nullptr;

    CleanupStalePlaceholders();  // of one that ran out of memory in this session
    ContentStorage storage(req.install_config.dest_storage_id);
    if(!storage.IsOpen()) { result.error_message = "Failed to open content storage"; return result; }

    ContentMetaDatabase meta_db(req.install_config.dest_storage_id);
    if(!meta_db.IsOpen()) { result.error_message = "Failed to open content meta database"; return result; }

    // Counted over the whole package, so what is shown never goes back.
    std::uint64_t finished = 0, current = 0, everything = 0;
    for(const auto &e : entries) {
        everything += e.size;
        NcmContentId id{};
        if(!ParseNcaId(e.name, id)) finished += e.size;  // tickets and notes
    }
    const ProgressCallback report = progress;
    progress = [&](const InstallProgress &p) {
        if(!report) return;
        InstallProgress whole = p;
        whole.bytes_done  = finished + std::min(p.bytes_done, current);
        whole.bytes_total = everything;
        report(whole);
    };

    std::vector<NcmContentId>      registered_ids;
    std::vector<NcmContentMetaKey> committed_keys;
    struct CleanupGuard {
        ContentStorage                 &storage;
        ContentMetaDatabase            &meta_db;
        std::vector<NcmContentId>      &ids;
        std::vector<NcmContentMetaKey> &keys;
        bool armed = true;
        ~CleanupGuard() {
            if(!armed) return;
            if(!keys.empty()) {
                for(const auto &key : keys) meta_db.Remove(key);
                meta_db.Commit();
            }
            for(const auto &id : ids) storage.Delete(id);
        }
    } cleanup{storage, meta_db, registered_ids, committed_keys};

    std::vector<const RemoteEntry *> tik_vec, cert_vec;
    for(const auto &e : entries) {
        std::string lo = e.name;
        std::transform(lo.begin(), lo.end(), lo.begin(),
                       [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        if(lo.size() >= 4 && lo.substr(lo.size() - 4) == ".tik")  tik_vec.push_back(&e);
        if(lo.size() >= 5 && lo.substr(lo.size() - 5) == ".cert") cert_vec.push_back(&e);
    }
    // Every ticket is attempted, pairing with the cert at the same index and
    // falling back to the first one when the counts do not match, so a package
    // with fewer certs than tickets is not skipped outright. A rejected ticket
    // is reported but does not abort: the content still installs, and titles
    // using standard crypto launch without it.
    std::size_t tickets_failed = 0;
    for(std::size_t i = 0; i < tik_vec.size(); i++) {
        const RemoteEntry *cert_e = nullptr;
        if(i < cert_vec.size())        cert_e = cert_vec[i];
        else if(!cert_vec.empty())     cert_e = cert_vec.front();

        std::vector<std::uint8_t> tik_buf, cert_buf;
        if(tik_vec[i]->size > kMaxTicketSize || (cert_e && cert_e->size > kMaxTicketSize)) { tickets_failed++; continue; }
        RangeRead(req, tik_vec[i]->offset, tik_vec[i]->size, tik_buf);
        if(cert_e) RangeRead(req, cert_e->offset, cert_e->size, cert_buf);

        const bool tik_ok  = tik_buf.size() == tik_vec[i]->size;
        const bool cert_ok = !cert_e || cert_buf.size() == cert_e->size;

        if(!tik_ok || !cert_ok ||
           !ImportTicket(tik_buf.data(), tik_buf.size(), cert_buf.data(), cert_buf.size())) {
            tickets_failed++;
        }
    }
    if(tickets_failed > 0) {
        result.warning = "Could not import " + std::to_string(tickets_failed) +
                         " ticket(s). The title may not launch.";
    }

    struct CnmtRecord { ContentMeta meta; NcmContentInfo cnmt_info; };
    std::vector<CnmtRecord> cnmt_records;

    for(const auto &e : entries) {
        std::string lo = e.name;
        std::transform(lo.begin(), lo.end(), lo.begin(),
                       [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        const bool is_cnmt = lo.size() > 9 && (
            lo.substr(lo.size() - 9) == ".cnmt.nca" ||
            lo.substr(lo.size() - 9) == ".cnmt.ncz");
        NcmContentId cnmt_id{};
        if(!is_cnmt || !ParseNcaId(e.name, cnmt_id)) continue;
        current = e.size;
        if(!storage.Has(cnmt_id) || req.install_config.reinstall_ncas) {
            bool ok = false;
            if(IsNczName(e.name) && hk) {
                ok = DecompressNczFromRangeReaderToStorage(
                    MakeHttpRangeReader(req, stop_callback), e.offset, e.size,
                    storage, cnmt_id, *hk,
                    [&](std::uint64_t done, std::uint64_t total) {
                        if(progress) progress(InstallProgress{done, total, e.name, 0, 0, true});
                    }, stop_callback);
            } else {
                ok = StreamPlainNcaToStorage(req, stop_callback, e.offset, e.size,
                                              storage, cnmt_id, hk, progress, 0, 0, e.name);
            }
            if(!ok) { result.error_message = "Failed to install CNMT NCA: " + e.name; return result; }
            registered_ids.push_back(cnmt_id);
        }
        finished += current;
        current = 0;

        std::vector<std::uint8_t> cnmt_data;
        if(!ReadCnmtFromInstalledNca(storage, cnmt_id, cnmt_data)) {
            result.error_message = "Failed to read CNMT: " + e.name; return result;
        }
        CnmtRecord rec{};
        rec.meta = ContentMeta(cnmt_data.data(), cnmt_data.size());
        rec.cnmt_info.content_id = cnmt_id;
        const std::uint64_t cnmt_size = storage.GetSize(cnmt_id);  // in the package it may be packed
        ncmU64ToContentInfoSize((cnmt_size ? cnmt_size : e.size) & 0xFFFFFFFFFFFFULL, &rec.cnmt_info);
        rec.cnmt_info.content_type = NcmContentType_Meta;
        cnmt_records.push_back(std::move(rec));
    }

    if(cnmt_records.empty()) { result.error_message = "No CNMT NCA found in package"; return result; }

    std::vector<NcmContentInfo> all_infos;
    for(auto &rec : cnmt_records) {
        auto infos = rec.meta.GetContentInfos();
        all_infos.insert(all_infos.end(), infos.begin(), infos.end());
    }

    // For the whole package: running out in the last part would throw all of it away.
    std::uint64_t missing = 0;
    for(const auto &info : all_infos) {
        std::uint64_t size = 0;
        ncmContentInfoSizeToU64(&info, &size);
        if(!storage.Has(info.content_id) || req.install_config.reinstall_ncas) missing += size;
    }
    if(!HasFreeSpaceFor(req.install_config.dest_storage_id, missing, result)) return result;

    const std::uint32_t total_ncas = static_cast<std::uint32_t>(all_infos.size());
    std::uint32_t nca_index = 0;

    for(const auto &info : all_infos) {
        nca_index++;
        const std::string id_hex = NcaIdToString(info.content_id);
        const RemoteEntry *entry = nullptr;
        for(const auto &e : entries) {
            NcmContentId id{};
            if(ParseNcaId(e.name, id) && std::memcmp(&id, &info.content_id, sizeof(id)) == 0) {
                entry = &e;
                break;
            }
        }
        if(storage.Has(info.content_id) && !req.install_config.reinstall_ncas) {
            if(entry) finished += entry->size;
            continue;
        }
        if(stop_callback && stop_callback()) { result.error_message = "Canceled"; return result; }
        if(!entry) { result.error_message = "Missing NCA: " + id_hex; return result; }
        current = entry->size;

        bool ok = false;
        if(IsNczName(entry->name) && hk) {
            ok = DecompressNczFromRangeReaderToStorage(
                MakeHttpRangeReader(req, stop_callback), entry->offset, entry->size,
                storage, info.content_id, *hk,
                [&](std::uint64_t done, std::uint64_t total) {
                    if(progress) progress(InstallProgress{done, total, entry->name,
                                                           nca_index, total_ncas, true});
                }, stop_callback);
        } else {
            ok = StreamPlainNcaToStorage(req, stop_callback, entry->offset, entry->size,
                                          storage, info.content_id, hk,
                                          progress, nca_index, total_ncas, entry->name);
        }
        if(!ok) { result.error_message = "Failed to install NCA: " + entry->name; return result; }
        registered_ids.push_back(info.content_id);
        finished += current;
        current = 0;
    }

    // Content meta is written only once every NCA is registered, so a failure
    // mid-install cannot leave a meta record pointing at content that the
    // cleanup guard is about to delete.
    struct DeferredPush { std::uint64_t base_title_id; NcmContentMetaKey key; };
    std::vector<DeferredPush> deferred_pushes;
    for(auto &rec : cnmt_records) {
        const auto key = rec.meta.GetContentMetaKey();
        ByteBuffer install_buf;
        if(!rec.meta.GetInstallContentMeta(install_buf, rec.cnmt_info, req.install_config.ignore_req_fw)) {
            result.error_message = "Failed to build install content meta"; return result;
        }
        const bool known = meta_db.Has(key);
        if(!meta_db.Set(key, install_buf.GetData(), install_buf.GetSize())) {
            result.error_message = "Failed to set content meta"; return result;
        }
        if(!meta_db.Commit()) {
            result.error_message = "Failed to commit content meta database"; return result;
        }
        if(!known) committed_keys.push_back(key);  // one that was there stays if this fails
        deferred_pushes.push_back({ rec.meta.GetApplicationId(), key });
        result.title_id = key.id;
    }

    for(const auto &dp : deferred_pushes) {
        if(!PushApplicationRecord(dp.base_title_id, req.install_config.dest_storage_id, dp.key)) {
            result.error_message = "Failed to push application record"; return result;
        }
    }

    result.success = true;
    cleanup.armed = false;
    return result;
}

// Writes the package as an uncompressed NSP in |install_config.folder|. The sizes
// are only known at the end, so the table is written first with room for them.
// Runs where the console keys do not exist: nothing here depends on them.
InstallResult SaveEntries(const StreamInstallRequest &req, const std::vector<RemoteEntry> &entries,
                          const ProgressCallback &progress, const std::function<bool()> &stop_callback) {
    InstallResult result;
    const InstallConfig &cfg = req.install_config;
    const std::string path = cfg.folder + "/" + cfg.file_name + ".nsp", temp = path + ".nbtmp";

    std::vector<Pfs0FileEntry> table(entries.size());
    std::string names;
    std::uint64_t source = 0, taken = 0;
    bool cnmt = false;
    for(std::size_t i = 0; i < entries.size(); i++) {
        std::string name = entries[i].name;
        if(IsNczName(name)) name.replace(name.size() - 3, 3, "nca");
        cnmt = cnmt || name.find(".cnmt.nca") != std::string::npos;
        table[i].string_table_offset = static_cast<std::uint32_t>(names.size());
        names += name;
        names += '\0';
        source += entries[i].size;
    }
    if(!cnmt) { result.error_message = "incomplete package: it has no CNMT"; return result; }
    const std::size_t bare = sizeof(Pfs0Header) + table.size() * sizeof(Pfs0FileEntry) + names.size();
    names.resize(names.size() + (0x20 - bare % 0x20) % 0x20, '\0');
    const Pfs0Header header{kMagicPfs0, static_cast<std::uint32_t>(table.size()), static_cast<std::uint32_t>(names.size()), 0};

    if(!HasFreeSpaceFor(NcmStorageId_SdCard, source, result)) return result;
    mkdir(cfg.folder.c_str(), 0777);
    std::FILE *out = std::fopen(temp.c_str(), "wb");
    if(!out) { result.error_message = "could not write to the SD card"; return result; }
    std::setvbuf(out, nullptr, _IONBF, 0);  // it already comes in large blocks

    auto put = [&](const void *d, std::size_t n) { return n == 0 || std::fwrite(d, 1, n, out) == n; };
    auto put_table = [&] {
        return put(&header, sizeof(header)) && put(table.data(), table.size() * sizeof(Pfs0FileEntry)) && put(names.data(), names.size());
    };
    bool written = put_table();

    const NczRangeReader from = MakeHttpRangeReader(req, stop_callback);
    std::vector<std::uint8_t> block;
    block.reserve(kNcmWriteSize);
    std::uint64_t at = 0;
    std::vector<std::vector<NczSectionEntry>> sections(entries.size());
    for(std::size_t i = 0; written && result.error_message.empty() && i < entries.size(); i++) {
        const RemoteEntry &e = entries[i];
        const bool packed = IsNczName(e.name);
        const std::uint64_t before = taken;
        table[i].data_offset = at;
        Sha256Context sha{};
        sha256ContextCreate(&sha);

        auto flush = [&] {
            sha256ContextUpdate(&sha, block.data(), block.size());
            written = put(block.data(), block.size());
            at += block.size();
            block.clear();
            return written;
        };
        auto write = [&](const std::uint8_t *d, std::size_t n) {
            while(n > 0) {
                const std::size_t take = std::min(kNcmWriteSize - block.size(), n);
                block.insert(block.end(), d, d + take);
                d += take;
                n -= take;
                if(block.size() == kNcmWriteSize && !flush()) return false;
            }
            return true;
        };
        // Counts what comes from the source, the only total known beforehand. The
        // table of an NCZ is read apart, and twice in part.
        const NczRangeReader counted = [&](std::uint64_t offset, std::uint64_t size, std::function<bool(const void *, std::size_t)> fn) {
            return from(offset, size, [&](const void *d, std::size_t n) {
                if(!fn(d, n)) return false;
                taken = std::min(taken + n, before + e.size);
                if(progress) progress(InstallProgress{taken, source, e.name, static_cast<std::uint32_t>(i + 1), static_cast<std::uint32_t>(entries.size()), packed});
                return true;
            });
        };
        const bool ok = (e.size == 0 ||
                         (packed ? DecompressNcz(counted, e.offset, e.size, write, stop_callback, &sections[i])
                                 : counted(e.offset, e.size, [&](const void *d, std::size_t n) { return write(static_cast<const std::uint8_t *>(d), n); })))
                        && flush();
        taken = before + e.size;
        table[i].file_size = at - table[i].data_offset;
        if(!ok) {
            result.error_message = stop_callback && stop_callback() ? "Canceled"
                                 : !written ? "could not write to the SD card"
                                 : "could not read or unpack " + e.name;
            break;
        }
        // The content ID is the start of the SHA-256 of the file.
        std::uint8_t digest[SHA256_HASH_SIZE]{};
        sha256ContextGetHash(&sha, digest);
        NcmContentId id{};
        if(ParseNcaId(e.name, id) && std::memcmp(digest, &id, sizeof(id)) != 0)
            result.error_message = "damaged file in the package: " + e.name;
    }
    if(result.error_message.empty()) written = written && std::fseek(out, 0, SEEK_SET) == 0 && put_table();
    written = std::fclose(out) == 0 && written;
    // A port that would install itself is replaced by the game it carries.
    for(std::size_t i = 0; written && result.error_message.empty() && i < entries.size(); i++) {
        if(sections[i].empty()) continue;
        const std::uint64_t data = sizeof(header) + table.size() * sizeof(Pfs0FileEntry) + names.size();
        const PortResult port = UnpackPort(temp, data + table[i].data_offset, sections[i], path, stop_callback, result.error_message);
        if(port != PortResult::Done) continue;
        std::remove(temp.c_str());
        result.success = true;
        return result;
    }
    if(result.error_message.empty() && written) {
        std::remove(path.c_str());
        written = std::rename(temp.c_str(), path.c_str()) == 0;
    }
    if(result.error_message.empty() && !written) result.error_message = "could not write to the SD card";
    result.success = result.error_message.empty();
    if(!result.success) std::remove(temp.c_str());
    return result;
}

enum class PkgFormat { Nsp, Xci, Unknown };

PkgFormat DetectFormat(const std::string &url) {
    const auto dot = url.find_last_of('.');
    if(dot == std::string::npos) return PkgFormat::Unknown;
    auto end = url.find_first_of("?#", dot);
    const std::string ext = url.substr(dot, end == std::string::npos ? std::string::npos : end - dot);
    std::string lo = ext;
    std::transform(lo.begin(), lo.end(), lo.begin(),
                   [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
    if(lo == ".nsp" || lo == ".nsz") return PkgFormat::Nsp;
    if(lo == ".xci" || lo == ".xcz") return PkgFormat::Xci;
    return PkgFormat::Unknown;
}

} // anon

static InstallResult Install(const StreamInstallRequest &asked, ProgressCallback progress, std::function<bool()> stop_callback) {
    InstallResult result;
    StreamInstallRequest req = asked;
    if(!req.http_opts.cancel) req.http_opts.cancel = stop_callback;  // also while the tables are read

    std::vector<RemoteEntry> entries;
    std::string parse_error;
    bool resolved = false;

    switch(DetectFormat(req.url)) {
        case PkgFormat::Nsp:
            resolved = ResolvePfs0Entries(req, entries, parse_error);
            break;
        case PkgFormat::Xci:
            resolved = ResolveXciEntries(req, entries, parse_error);
            break;
        default: {
            resolved = ResolvePfs0Entries(req, entries, parse_error);
            if(!resolved) {
                entries.clear();
                std::string xci_err;
                if(ResolveXciEntries(req, entries, xci_err)) {
                    resolved = true;
                    parse_error.clear();
                }
            }
            break;
        }
    }

    if(!resolved) {
        result.error_message = "Failed to parse package: " + parse_error;
        return result;
    }

    appletSetMediaPlaybackState(true);
    result = req.install_config.folder.empty()
        ? InstallRemoteEntries(req, entries, std::move(progress), std::move(stop_callback))
        : SaveEntries(req, entries, progress, stop_callback);
    appletSetMediaPlaybackState(false);
    return result;
}

InstallResult StreamInstallFromUrl(const StreamInstallRequest &req,
                                    ProgressCallback progress,
                                    std::function<bool()> stop_callback) {
    // It runs on threads, where an exception would end the app. The usual one is memory.
    try {
        return Install(req, std::move(progress), std::move(stop_callback));
    }
    catch(const std::exception &e) {
        appletSetMediaPlaybackState(false);
        InstallResult result;
        result.error_message = std::string("Could not install: ") + e.what();
        return result;
    }
}

}
