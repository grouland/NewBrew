// switch.h first: it wraps the libnx C headers in extern "C", and ncm_types.h
// (pulled in transitively below) includes crypto/sha256.h without that guard —
// so anything reaching sha256.h before switch.h gets C++-mangled symbols.
#include <switch.h>

#include <install/StreamInstallEngine.hpp>
#include <install/ContentMeta.hpp>
#include <install/CryptoUtils.hpp>
#include <install/Leftovers.hpp>
#include <install/NcaStructs.hpp>
#include <install/NcmWrapper.hpp>
#include <install/NszDecompressor.hpp>
#include <install/Pipeline.hpp>
#include <install/PortUnpacker.hpp>
#include <install/ns_ext_ipc.h>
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
constexpr int           kMaxRetries      = 3;
constexpr int           kRetryBaseMs     = 1500;
constexpr std::uint64_t kFreeSpaceMargin = 64ull * 1024 * 1024;

// What a package may say about itself, so that a broken one cannot ask for all the memory.
constexpr std::uint64_t kMaxTableSize  = 32ull * 1024 * 1024;
constexpr std::uint64_t kMaxTicketSize = 256 * 1024;
constexpr std::uint64_t kXciKeyArea    = 0x1000;

// A zero reading means the query failed and is not treated as a full storage.
bool HasFreeSpaceFor(NcmStorageId storage_id, std::uint64_t bytes, InstallResult &result) {
    const bool card = storage_id == NcmStorageId_SdCard;
    s64 console = 0;
    if(!card && R_FAILED(nsGetFreeSpaceSize(storage_id, &console))) console = 0;
    const std::uint64_t freeb = card ? download::FreeBytes("sdmc:/") : static_cast<std::uint64_t>(std::max<s64>(0, console));
    if(freeb == 0 || freeb >= bytes + kFreeSpaceMargin) return true;

    result.problem = Problem::Space;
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
    r.problem = Problem::Storage;
    std::FILE *f = std::fopen(url.c_str(), "rb");
    if(!f) { r.error = "cannot open the file"; return r; }
    if(std::fseek(f, static_cast<long>(offset), SEEK_SET) != 0) r.error = "cannot read the file";
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(std::min<std::uint64_t>(size, 256 * 1024)));
    while(r.error.empty() && r.bytes < size) {
        if(opts.cancel && opts.cancel()) { r.error = "canceled"; r.problem = Problem::Canceled; break; }
        const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(size - r.bytes, buf.size()));
        const std::size_t n    = std::fread(buf.data(), 1, want, f);
        if(n > 0 && !write_fn(buf.data(), n)) { r.error = "write callback aborted"; break; }
        r.bytes += n;
        if(n < want) { if(std::ferror(f)) r.error = "cannot read the file"; break; }
    }
    std::fclose(f);
    r.success = r.error.empty();
    if(r.success) r.problem = Problem::None;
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
        if(stop_cb && stop_cb()) { r.error = "canceled"; r.problem = Problem::Canceled; return r; }
        r = fn();
        if(r.success) return r;
        if(attempt < kMaxRetries) {
            WaitRetry(attempt, stop_cb);
        }
    }
    return r;
}

// Why a reader stopped. None: it brought everything, or whoever was using it gave up.
struct ReadFailure {
    Problem     problem = Problem::None;
    std::string error;
};

// |why| is written on the thread of the reader, and only read after it.
RangeReader MakeHttpRangeReader(const StreamInstallRequest &req,
                                std::function<bool()> stop_cb, ReadFailure &why) {
    return [req, stop_cb, &why](std::uint64_t offset, std::uint64_t size,
                                std::function<bool(const void *, std::size_t)> write_fn) -> bool {
        net::HttpOptions opts = req.http_opts;
        opts.cancel = stop_cb;
        why = {};
        // What was delivered has already been used: a retry goes on from there.
        std::uint64_t got = 0;
        bool refused = false;
        for(int attempt = 0; attempt <= kMaxRetries; attempt++) {
            if(stop_cb && stop_cb()) { why = {Problem::Canceled, "canceled"}; return false; }
            const std::uint64_t before = got;
            const net::StreamResult r = StreamRange(req.url, offset + got, size - got, [&](const void *d, std::size_t n) -> bool {
                n = static_cast<std::size_t>(std::min<std::uint64_t>(n, size - got));
                if(n > 0 && !write_fn(d, n)) { refused = true; return false; }
                got += n;
                return true;
            }, opts);
            if(got == size) { why = {}; return true; }
            if(refused) { why = {}; return false; }
            why = r.success ? ReadFailure{Problem::Network, "the connection ended too early"} : ReadFailure{r.problem, r.error};
            if(got > before) attempt = 0;  // it moved: this is a new problem
            if(attempt < kMaxRetries) {
                WaitRetry(attempt, stop_cb);
            }
        }
        return false;
    };
}

bool RangeRead(const StreamInstallRequest &req, std::uint64_t offset, std::uint64_t size,
               std::vector<std::uint8_t> &out, ReadFailure *why = nullptr) {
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
            sr.error   = "the file ends too early";
            sr.problem = Problem::Damaged;
        }
        return sr;
    }, req.http_opts.cancel);
    if(!r.success && why) *why = {r.problem, r.error};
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

bool ResolvePfs0Entries(const StreamInstallRequest &req, std::vector<RemoteEntry> &out_entries, ReadFailure &why) {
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
        why = {initial.problem, "Failed to fetch NSP header: " + initial.error};
        return false;
    }

    if(recv < sizeof(Pfs0Header)) { why = {Problem::Format, "File too small to be a valid NSP"}; return false; }

    Pfs0Header header;  // a copy: |buf| may move below
    std::memcpy(&header, buf.data(), sizeof(header));
    const auto *hdr = &header;
    if(hdr->magic != kMagicPfs0 || hdr->file_count == 0) {
        why = {Problem::Format, "Not a valid NSP (bad PFS0 magic)"};
        return false;
    }

    const std::size_t entry_bytes  = static_cast<std::size_t>(hdr->file_count) * sizeof(Pfs0FileEntry);
    const std::size_t string_bytes = hdr->string_table_size;
    const std::size_t header_total = sizeof(Pfs0Header) + entry_bytes + string_bytes;

    if(header_total > kMaxTableSize) { why = {Problem::Format, "Not a valid NSP (its table is too large)"}; return false; }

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
        if(!r.success) { why = {r.problem, "Failed to fetch complete PFS0 table: " + r.error}; return false; }
    }

    const std::uint64_t data_start = static_cast<std::uint64_t>(header_total);
    const auto *entries = reinterpret_cast<const Pfs0FileEntry *>(buf.data() + sizeof(Pfs0Header));
    const char *str_tbl = reinterpret_cast<const char *>(buf.data() + sizeof(Pfs0Header) + entry_bytes);

    out_entries.reserve(hdr->file_count);
    for(std::uint32_t i = 0; i < hdr->file_count; i++) {
        RemoteEntry e;
        if(!TableName(str_tbl, string_bytes, entries[i].string_table_offset, e.name)) {
            why = {Problem::Damaged, "damaged file table"};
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

bool ResolveXciEntries(const StreamInstallRequest &req, std::vector<RemoteEntry> &out_entries, ReadFailure &why) {
    // A full copy of the card has its keys first, and every offset counts from after them.
    std::uint64_t card = 0;
    XciHeaderFields xci{};
    for(const std::uint64_t at : {std::uint64_t{0}, kXciKeyArea}) {
        std::vector<std::uint8_t> head;
        if(!RangeRead(req, at, sizeof(xci), head, &why)) {
            why.error = "Failed to fetch XCI header: " + why.error;
            return false;
        }
        std::memcpy(&xci, head.data(), sizeof(xci));
        card = at;
        if(xci.magic == kMagicXci) break;
    }
    if(xci.magic != kMagicXci) {
        why = {Problem::Format, "Not a valid XCI (bad HEAD magic)"};
        return false;
    }

    const std::uint64_t root_hfs0_abs = card + xci.hfs0_offset;

    std::vector<std::uint8_t> root_hdr_buf;
    if(!RangeRead(req, root_hfs0_abs, kPrefetchSize, root_hdr_buf, &why)) {
        why.error = "Failed to fetch XCI root HFS0: " + why.error;
        return false;
    }

    std::vector<RemoteEntry> root_partitions;
    {
        std::string err;
        if(!ParseHfs0Block(root_hdr_buf.data(), root_hdr_buf.size(),
                            root_hfs0_abs, root_partitions, err)) {
            why = {Problem::Damaged, "XCI root HFS0: " + err};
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
    if(!secure_entry) { why = {Problem::Damaged, "XCI has no 'secure' partition"}; return false; }

    std::vector<std::uint8_t> sec_hdr_buf;
    if(!RangeRead(req, secure_entry->offset, kPrefetchSize, sec_hdr_buf, &why)) {
        why.error = "Failed to fetch XCI secure partition: " + why.error;
        return false;
    }

    if(sec_hdr_buf.size() >= sizeof(Hfs0Header)) {
        const auto *shdr = reinterpret_cast<const Hfs0Header *>(sec_hdr_buf.data());
        if(shdr->magic == kMagicHfs0) {
            const std::size_t need = sizeof(Hfs0Header)
                + static_cast<std::size_t>(shdr->file_count) * sizeof(Hfs0FileEntry)
                + shdr->string_table_size;
            if(need > kMaxTableSize) { why = {Problem::Format, "Not a valid XCI (its table is too large)"}; return false; }
            if(need > sec_hdr_buf.size()) {
                if(!RangeRead(req, secure_entry->offset, need, sec_hdr_buf, &why)) {
                    why.error = "Failed to fetch complete XCI secure HFS0 table: " + why.error;
                    return false;
                }
            }
        }
    }

    std::string err;
    if(!ParseHfs0Block(sec_hdr_buf.data(), sec_hdr_buf.size(),
                        secure_entry->offset, out_entries, err)) {
        why = {Problem::Damaged, "XCI secure HFS0: " + err};
        return false;
    }
    return true;
}

// Puts one content in the console, from the bytes of the original file in order.
//
// Its ID is the first 16 bytes of the SHA-256 of that file: the bytes are hashed as they
// come and compared before it is registered. The hash is of what came, not of what is
// written, because the header may be changed.
class ContentWriter {
    public:
        ContentWriter(ContentStorage &storage, NcmStorageId where, const NcmContentId &id, const HeaderKey *key,
                      const std::string &url, bool keep_parts)
            : storage_(storage), where_(where), id_(id), key_(key), url_(url), keep_parts_(keep_parts) {}

        // What an earlier try left of it. 0 = nothing.
        std::uint64_t Resume() {
            const auto held = leftovers::Take(where_, id_, url_);
            if(!held) return 0;
            if(held->written < kNcaHeaderSize || held->written > held->size || !storage_.ResumePlaceholder(id_, held->size)) {
                storage_.DropPlaceholder(id_);
                return 0;
            }
            sha_  = held->sha;
            size_ = held->size;
            done_ = at_ = held->written;
            Open();
            return done_;
        }

        // |packed|: the file has another size, which is only in the header.
        void Start(std::uint64_t file_size, bool packed) {
            if(out_) {  // what was resumed is of no use after all
                out_->Finish();
                out_.reset();
                storage_.DropPlaceholder(id_);
            }
            sha256ContextCreate(&sha_);
            head_.clear();
            done_ = at_ = size_ = 0;
            file_size_ = file_size;
            packed_    = packed;
        }

        bool Write(const std::uint8_t *data, std::size_t size) {
            if(!out_) {
                const std::size_t take = std::min<std::size_t>(kNcaHeaderSize - head_.size(), size);
                head_.insert(head_.end(), data, data + take);
                data += take;
                size -= take;
                if(head_.size() < kNcaHeaderSize) return true;
                if(!Create()) return false;
            }
            // Past the size in its header there may be padding of the package.
            size = static_cast<std::size_t>(std::min<std::uint64_t>(size, size_ - done_));
            if(size == 0) return true;
            sha256ContextUpdate(&sha_, data, size);
            done_ += size;
            return out_->Write(data, size);
        }

        std::uint64_t Done() const { return done_; }
        std::uint64_t Size() const { return size_; }

        bool Finish() {
            if(!out_) return Fail(problem_ == Problem::None ? Problem::Damaged : problem_, error_.empty() ? "it is too small" : error_);
            const bool written = out_->Finish();
            out_.reset();
            if(!written) return Discard(Problem::Storage, "could not write to the console: " + storage_.LastError());
            std::uint8_t digest[SHA256_HASH_SIZE]{};
            sha256ContextGetHash(&sha_, digest);
            if(done_ != size_ || std::memcmp(digest, &id_, sizeof(id_)) != 0) return Discard(Problem::Damaged, "its content is not what it should be");
            // Before it exists, so that nothing is left behind unknown.
            leftovers::AddContent(where_, id_, url_);
            // A failed Register() must fail the content: the old bytes, if any, are what
            // would be launched.
            if(!storage_.Register(id_, id_)) return Discard(Problem::System, "the console did not accept it: " + storage_.LastError());
            storage_.DeletePlaceholder(id_);
            return true;
        }

        // It stopped halfway for a reason that is not of the content: what is here stays
        // for the next try, when that is wanted and it is worth it.
        void Suspend(bool can_go_on) {
            if(!out_) return;
            const bool written = out_->Finish();
            out_.reset();
            if(!written) { Discard(Problem::Storage, "could not write to the console: " + storage_.LastError()); return; }
            if(!can_go_on || !keep_parts_ || done_ < kWorthKeeping || at_ != done_) { storage_.DeletePlaceholder(id_); return; }
            storage_.FlushPlaceholders();  // the hash says it is all there
            leftovers::Hold(where_, id_, url_, {done_, size_, sha_});
            storage_.KeepPlaceholder();
        }

        Problem Why() const { return problem_; }
        const std::string &Error() const { return error_; }

    private:
        static constexpr std::uint64_t kWorthKeeping = 8 * 1024 * 1024;

        ContentStorage     &storage_;
        const NcmStorageId  where_;
        const NcmContentId  id_;
        const HeaderKey    *key_;
        const std::string  &url_;
        const bool          keep_parts_;
        Sha256Context       sha_{};
        std::vector<std::uint8_t> head_;
        std::uint64_t file_size_ = 0, size_ = 0;
        std::uint64_t done_ = 0;  // taken in and hashed
        std::uint64_t at_ = 0;    // written, on the thread of |out_|
        bool          packed_ = false;
        std::unique_ptr<WriteBehind> out_;
        Problem     problem_ = Problem::None;
        std::string error_;

        bool Fail(Problem problem, const std::string &error) {
            problem_ = problem;
            error_   = error;
            return false;
        }
        bool Discard(Problem problem, const std::string &error) {
            storage_.DeletePlaceholder(id_);
            return Fail(problem, error);
        }

        void Open() {
            out_ = std::make_unique<WriteBehind>([this](const std::uint8_t *d, std::size_t n) {
                if(!storage_.WritePlaceholder(id_, at_, d, n)) return false;
                at_ += n;
                return true;
            }, size_ - at_);
        }

        bool Create() {
            sha256ContextUpdate(&sha_, head_.data(), head_.size());
            size_ = file_size_;
            NcaHeader dec{};
            std::memcpy(&dec, head_.data(), sizeof(dec));
            if(key_) DecryptNcaHeader(&dec, kNcaHeaderSize, *key_);
            const bool known = key_ && dec.magic == kMagicNca3;
            if(known && dec.nca_size >= kNcaHeaderSize && (packed_ || dec.nca_size <= file_size_)) size_ = dec.nca_size;
            else if(packed_) return Fail(Problem::Damaged, "its header could not be read");
            if(known && dec.distribution != 0) {
                dec.distribution = 0;
                EncryptNcaHeader(&dec, kNcaHeaderSize, *key_);
                std::memcpy(head_.data(), &dec, kNcaHeaderSize);
            }
            // Delete() first, not just DeletePlaceholder(): if this content ID was
            // already fully registered by an earlier attempt (possibly corrupt or
            // incomplete), leaving it registered makes Register() a silent no-op
            // against stale data instead of writing the fresh bytes.
            storage_.Delete(id_);
            storage_.DeletePlaceholder(id_);
            if(!storage_.CreatePlaceholder(id_, size_)) return Discard(Problem::Storage, "the console did not make room for it: " + storage_.LastError());
            Open();
            done_ = head_.size();
            return out_->Write(head_.data(), head_.size());
        }
};

// One content of the package, plain or packed, from the network to the console: it is
// read on one thread, unpacked and hashed on this one and written on another.
bool InstallContent(const StreamInstallRequest &req, const RemoteEntry &entry, const NcmContentId &id, ContentStorage &storage,
                    const HeaderKey *key, const ProgressCallback &progress, const std::function<bool()> &stop_cb, InstallResult &result) {
    const bool packed = IsNczName(entry.name);
    ReadFailure why;
    const RangeReader from = ReadAhead(MakeHttpRangeReader(req, stop_cb, why));
    ContentWriter to(storage, req.install_config.dest_storage_id, id, key, req.url, req.install_config.keep_parts);
    const auto write = [&](const std::uint8_t *d, std::size_t n) { return to.Write(d, n); };
    const std::uint64_t had = to.Resume();

    bool ok, can_go_on = !packed || had > 0;
    if(packed) {
        NczOptions options;
        options.stop  = stop_cb;
        options.from  = had;
        options.blocks = &can_go_on;
        options.begin = [&](std::uint64_t at) { if(at == 0) to.Start(entry.size, true); return true; };
        if(progress) options.progress = [&](std::uint64_t done, std::uint64_t total) { progress(InstallProgress{done, total}); };
        ok = DecompressNcz(from, entry.offset, entry.size, write, options);
    } else {
        if(had == 0) to.Start(entry.size, false);
        ok = from(entry.offset + had, entry.size - had, [&](const void *d, std::size_t n) {
            if(!write(static_cast<const std::uint8_t *>(d), n)) return false;
            if(progress) progress(InstallProgress{to.Done(), entry.size});
            return true;
        });
    }
    if(ok && to.Finish()) return true;

    const bool canceled = stop_cb && stop_cb();
    if(!ok) {
        // A bad package is known by the reader having brought all that was asked.
        if(canceled || why.problem != Problem::None) {
            to.Suspend(can_go_on);
            if(canceled || to.Why() == Problem::None) {
                result.problem       = canceled ? Problem::Canceled : why.problem;
                result.error_message = canceled ? "canceled" : why.error;
            }
        } else if(to.Finish()) return true;  // it says what went wrong here, and cleans up
    }
    if(result.problem == Problem::None) {
        result.problem       = to.Why() == Problem::None ? Problem::Damaged : to.Why();
        result.error_message = to.Error().empty() ? "it could not be unpacked" : to.Error();
    }
    result.error_message = entry.name + ": " + result.error_message;
    return false;
}

std::string VersionText(std::uint32_t major, std::uint32_t minor, std::uint32_t micro) {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
}

// What may keep the title from opening, told before the long part.
void Warn(const std::vector<ContentMeta> &metas, const NoticeCallback &notice) {
    std::uint32_t need = 0;
    bool no_base = false, older = false;
    for(const auto &m : metas) {
        const auto key = m.GetContentMetaKey();
        need = std::max(need, m.GetRequiredSystemVersion());
        const std::uint64_t game = m.GetApplicationId();
        const bool comes = std::any_of(metas.begin(), metas.end(), [&](const ContentMeta &o) { return o.GetContentMetaKey().id == game; });
        const bool add_on = key.type == NcmContentMetaType_Patch || key.type == NcmContentMetaType_AddOnContent || key.type == NcmContentMetaType_DataPatch;
        if(add_on && !comes && !HasBaseGame(game)) no_base = true;
        std::uint32_t installed = 0;
        if(InstalledVersion(game, key.id, static_cast<NcmContentMetaType>(key.type), installed) && installed > key.version) older = true;
    }
    const std::uint32_t major = need >> 26, minor = need >> 20 & 0x3F, micro = need >> 16 & 0xF, have = hosversionGet();
    if(MAKEHOSVERSION(major, minor, micro) > have)
        notice({InstallNotice::Kind::Firmware, VersionText(major, minor, micro), VersionText(HOSVER_MAJOR(have), HOSVER_MINOR(have), HOSVER_MICRO(have))});
    if(no_base) notice({InstallNotice::Kind::NoBase, "", ""});
    if(older) notice({InstallNotice::Kind::Older, "", ""});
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
    if(!storage.IsOpen()) { result.problem = Problem::System; result.error_message = "Failed to open content storage: " + storage.LastError(); return result; }

    ContentMetaDatabase meta_db(req.install_config.dest_storage_id);
    if(!meta_db.IsOpen()) { result.problem = Problem::System; result.error_message = "Failed to open content meta database: " + meta_db.LastError(); return result; }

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
        const bool                      keep;  // the contents, for the next try
        bool armed = true;
        ~CleanupGuard() {
            if(!armed) return;
            if(!keys.empty()) {
                for(const auto &key : keys) meta_db.Remove(key);
                meta_db.Commit();
            }
            if(!keep) for(const auto &id : ids) storage.Delete(id);
        }
    } cleanup{storage, meta_db, registered_ids, committed_keys, req.install_config.keep_parts};
    const auto notice = [&](const InstallNotice &n) { if(req.on_notice) req.on_notice(n); };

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
    if(tickets_failed > 0) notice({InstallNotice::Kind::Tickets, "", ""});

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
        if(!storage.Has(cnmt_id)) {
            if(!InstallContent(req, e, cnmt_id, storage, hk, progress, stop_callback, result)) return result;
            registered_ids.push_back(cnmt_id);
        }
        finished += current;
        current = 0;

        std::vector<std::uint8_t> cnmt_data;
        if(!ReadCnmtFromInstalledNca(storage, cnmt_id, cnmt_data)) {
            result.problem = Problem::System; result.error_message = "Failed to read CNMT: " + e.name; return result;
        }
        CnmtRecord rec{};
        rec.meta = ContentMeta(cnmt_data.data(), cnmt_data.size());
        rec.cnmt_info.content_id = cnmt_id;
        const std::uint64_t cnmt_size = storage.GetSize(cnmt_id);  // in the package it may be packed
        ncmU64ToContentInfoSize((cnmt_size ? cnmt_size : e.size) & 0xFFFFFFFFFFFFULL, &rec.cnmt_info);
        rec.cnmt_info.content_type = NcmContentType_Meta;
        cnmt_records.push_back(std::move(rec));
    }

    if(cnmt_records.empty()) { result.problem = Problem::Format; result.error_message = "No CNMT NCA found in package"; return result; }
    {
        std::vector<ContentMeta> metas;
        for(const auto &rec : cnmt_records) metas.push_back(rec.meta);
        Warn(metas, notice);
    }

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
        // What is held since the last try has its whole room already.
        if(!storage.Has(info.content_id)) missing += size - std::min(size, leftovers::Reserved(req.install_config.dest_storage_id, info.content_id, req.url));
    }
    if(!HasFreeSpaceFor(req.install_config.dest_storage_id, missing, result)) return result;

    for(const auto &info : all_infos) {
        const std::string id_hex = NcaIdToString(info.content_id);
        const RemoteEntry *entry = nullptr;
        for(const auto &e : entries) {
            NcmContentId id{};
            if(ParseNcaId(e.name, id) && std::memcmp(&id, &info.content_id, sizeof(id)) == 0) {
                entry = &e;
                break;
            }
        }
        if(storage.Has(info.content_id)) {
            if(entry) finished += entry->size;
            continue;
        }
        if(stop_callback && stop_callback()) { result.problem = Problem::Canceled; result.error_message = "Canceled"; return result; }
        if(!entry) { result.problem = Problem::Damaged; result.error_message = "Missing NCA: " + id_hex; return result; }
        current = entry->size;

        if(!InstallContent(req, *entry, info.content_id, storage, hk, progress, stop_callback, result)) return result;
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
            result.problem = Problem::Damaged; result.error_message = "Failed to build install content meta"; return result;
        }
        const bool known = meta_db.Has(key);
        if(!meta_db.Set(key, install_buf.GetData(), install_buf.GetSize())) {
            result.problem = Problem::System; result.error_message = "Failed to set content meta: " + meta_db.LastError(); return result;
        }
        if(!meta_db.Commit()) {
            result.problem = Problem::System; result.error_message = "Failed to commit content meta database: " + meta_db.LastError(); return result;
        }
        if(!known) committed_keys.push_back(key);  // one that was there stays if this fails
        deferred_pushes.push_back({ rec.meta.GetApplicationId(), key });
    }

    for(const auto &dp : deferred_pushes) {
        std::string code;
        if(!PushApplicationRecord(dp.base_title_id, req.install_config.dest_storage_id, dp.key, code)) {
            result.problem = Problem::System; result.error_message = "Failed to push application record: " + code; return result;
        }
    }

    result.success = true;
    cleanup.armed = false;

    // Only now that the new one is whole. What fails here only leaves space taken.
    std::vector<NcmContentId> keep;
    for(const auto &rec : cnmt_records) keep.push_back(rec.cnmt_info.content_id);
    for(const auto &info : all_infos) keep.push_back(info.content_id);
    leftovers::Settle(req.url, req.install_config.dest_storage_id, keep);
    for(const auto &dp : deferred_pushes) {
        RemoveOlderVersions(dp.base_title_id, dp.key, req.install_config.dest_storage_id, keep);
        // The console keeps the name and the icon of a title; they may be others now.
        nsInvalidateApplicationControlCache(dp.base_title_id);
    }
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
    if(!cnmt) { result.problem = Problem::Format; result.error_message = "incomplete package: it has no CNMT"; return result; }
    const std::size_t bare = sizeof(Pfs0Header) + table.size() * sizeof(Pfs0FileEntry) + names.size();
    names.resize(names.size() + (0x20 - bare % 0x20) % 0x20, '\0');
    const Pfs0Header header{kMagicPfs0, static_cast<std::uint32_t>(table.size()), static_cast<std::uint32_t>(names.size()), 0};

    if(!HasFreeSpaceFor(NcmStorageId_SdCard, source, result)) return result;
    mkdir(cfg.folder.c_str(), 0777);
    std::FILE *out = std::fopen(temp.c_str(), "wb");
    if(!out) { result.problem = Problem::Storage; result.error_message = "could not write to the SD card"; return result; }
    std::setvbuf(out, nullptr, _IONBF, 0);  // it already comes in large blocks

    auto put = [&](const void *d, std::size_t n) { return n == 0 || std::fwrite(d, 1, n, out) == n; };
    auto put_table = [&] {
        return put(&header, sizeof(header)) && put(table.data(), table.size() * sizeof(Pfs0FileEntry)) && put(names.data(), names.size());
    };
    bool written = put_table();

    ReadFailure why;
    const RangeReader from = ReadAhead(MakeHttpRangeReader(req, stop_callback, why));
    std::uint64_t at = 0;
    std::vector<std::vector<NczSectionEntry>> sections(entries.size());
    for(std::size_t i = 0; written && result.error_message.empty() && i < entries.size(); i++) {
        const RemoteEntry &e = entries[i];
        const bool packed = IsNczName(e.name);
        const std::uint64_t before = taken;
        table[i].data_offset = at;
        Sha256Context sha{};
        sha256ContextCreate(&sha);

        WriteBehind behind(put, e.size);
        auto write = [&](const std::uint8_t *d, std::size_t n) {
            sha256ContextUpdate(&sha, d, n);
            at += n;
            return behind.Write(d, n);
        };
        // Counts what comes from the source, the only total known beforehand. The
        // table of an NCZ is read apart, and twice in part.
        const RangeReader counted = [&](std::uint64_t offset, std::uint64_t size, std::function<bool(const void *, std::size_t)> fn) {
            return from(offset, size, [&](const void *d, std::size_t n) {
                if(!fn(d, n)) return false;
                taken = std::min(taken + n, before + e.size);
                if(progress) progress(InstallProgress{taken, source});
                return true;
            });
        };
        NczOptions options;
        options.stop     = stop_callback;
        options.sections = &sections[i];
        const bool read = e.size == 0 ||
                          (packed ? DecompressNcz(counted, e.offset, e.size, write, options)
                                  : counted(e.offset, e.size, [&](const void *d, std::size_t n) { return write(static_cast<const std::uint8_t *>(d), n); }));
        written = behind.Finish();
        const bool ok = read && written;
        taken = before + e.size;
        table[i].file_size = at - table[i].data_offset;
        if(!ok) {
            if(stop_callback && stop_callback()) why = {Problem::Canceled, "Canceled"};
            else if(!written) why = {Problem::Storage, "could not write to the SD card"};
            else if(why.problem == Problem::None) why = {Problem::Damaged, "could not unpack " + e.name};
            else why.error = "could not read " + e.name + ": " + why.error;
            result.problem       = why.problem;
            result.error_message = why.error;
            break;
        }
        // The content ID is the start of the SHA-256 of the file.
        std::uint8_t digest[SHA256_HASH_SIZE]{};
        sha256ContextGetHash(&sha, digest);
        NcmContentId id{};
        if(ParseNcaId(e.name, id) && std::memcmp(digest, &id, sizeof(id)) != 0) {
            result.problem       = Problem::Damaged;
            result.error_message = "damaged file in the package: " + e.name;
        }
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
    if(result.error_message.empty() && !written) { result.problem = Problem::Storage; result.error_message = "could not write to the SD card"; }
    result.success = result.error_message.empty();
    if(!result.success && result.problem == Problem::None) result.problem = Problem::Storage;  // of the port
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
    ReadFailure why;
    bool resolved = false;

    switch(DetectFormat(req.url)) {
        case PkgFormat::Nsp:
            resolved = ResolvePfs0Entries(req, entries, why);
            break;
        case PkgFormat::Xci:
            resolved = ResolveXciEntries(req, entries, why);
            break;
        default: {
            resolved = ResolvePfs0Entries(req, entries, why);
            if(!resolved && (why.problem == Problem::Format || why.problem == Problem::Damaged)) {
                entries.clear();
                ReadFailure other;
                resolved = ResolveXciEntries(req, entries, other);
            }
            break;
        }
    }

    if(!resolved) {
        result.problem       = why.problem;
        result.error_message = "Failed to parse package: " + why.error;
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
        result.problem       = Problem::Memory;
        result.error_message = std::string("Could not install: ") + e.what();
        return result;
    }
}

}
