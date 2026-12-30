#include <switch.h>

#include <install/ZipStream.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

#include <nlohmann/json.hpp>
#include <zlib.h>

#include <app/Erase.hpp>
#include <app/Files.hpp>
#include <install/ArchiveInstaller.hpp>
#include <install/NcmWrapper.hpp>
#include <install/Pipeline.hpp>

namespace pinx::install {
namespace {

using pinx::app::Problem;

constexpr std::size_t   kBuffer      = 512 * 1024, kWindow = 32 * 1024;
constexpr std::uint64_t kGap         = 1024 * 1024;  // more than this is not downloaded only to be thrown away
constexpr double        kSaveEvery   = 15;
constexpr int           kMaxRetries  = 3, kRetryBaseMs = 1500;
constexpr const char   *kNotWritten  = "could not write to the SD card";

template <class T>
T Field(const std::uint8_t *p) { T v; std::memcpy(&v, p, sizeof(v)); return v; }

double Now() { return static_cast<double>(armTicksToNs(armGetSystemTick())) / 1e9; }

}

bool ReadZip(const ZipRead &read, std::uint64_t size, std::vector<ZipEntry> &out, std::string &error, std::uint32_t *mark) {
    // The end record is followed only by a comment of up to 64 KB.
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(std::min<std::uint64_t>(size, 65557)));
    if(tail.size() < 22) { error = "not a valid zip"; return false; }
    const std::uint64_t tail_at = size - tail.size();
    if(!read(tail_at, tail.data(), tail.size())) { error = "cannot read the archive"; return false; }
    std::size_t end = tail.size() - 22;
    while(Field<std::uint32_t>(&tail[end]) != 0x06054b50) {
        if(end == 0) { error = "not a valid zip"; return false; }
        --end;
    }
    std::uint64_t count = Field<std::uint16_t>(&tail[end + 10]);
    std::uint64_t bytes = Field<std::uint32_t>(&tail[end + 12]);
    std::uint64_t start = Field<std::uint32_t>(&tail[end + 16]);
    if((count == 0xFFFF || bytes == 0xFFFFFFFF || start == 0xFFFFFFFF) && end >= 20 &&
       Field<std::uint32_t>(&tail[end - 20]) == 0x07064b50) {
        std::uint8_t big[56];
        if(!read(Field<std::uint64_t>(&tail[end - 12]), big, sizeof(big)) || Field<std::uint32_t>(big) != 0x06064b50) {
            error = "not a valid zip"; return false;
        }
        count = Field<std::uint64_t>(big + 32);
        bytes = Field<std::uint64_t>(big + 40);
        start = Field<std::uint64_t>(big + 48);
    }
    if(bytes > 64 * 1024 * 1024 || start > size || bytes > size - start) { error = "not a valid zip"; return false; }

    std::vector<std::uint8_t> dir(static_cast<std::size_t>(bytes));
    if(start >= tail_at) std::copy_n(tail.begin() + static_cast<std::ptrdiff_t>(start - tail_at), dir.size(), dir.begin());
    else if(!read(start, dir.data(), dir.size())) { error = "cannot read the archive"; return false; }
    if(mark) *mark = crc32Calculate(dir.data(), dir.size());
    std::size_t at = 0;
    for(std::uint64_t i = 0; i < count; ++i) {
        if(dir.size() - at < 46 || Field<std::uint32_t>(&dir[at]) != 0x02014b50) { error = "damaged zip directory"; return false; }
        const std::uint8_t *p = &dir[at];
        const std::size_t name = Field<std::uint16_t>(p + 28), extra = Field<std::uint16_t>(p + 30), comment = Field<std::uint16_t>(p + 32);
        if(dir.size() - at < 46 + name + extra + comment) { error = "damaged zip directory"; return false; }
        ZipEntry e;
        e.flags  = Field<std::uint16_t>(p + 8);
        e.method = Field<std::uint16_t>(p + 10);
        e.crc    = Field<std::uint32_t>(p + 16);
        e.packed = Field<std::uint32_t>(p + 20);
        e.size   = Field<std::uint32_t>(p + 24);
        e.offset = Field<std::uint32_t>(p + 42);
        e.name.assign(reinterpret_cast<const char *>(p + 46), name);
        std::replace(e.name.begin(), e.name.end(), '\\', '/');
        const bool link = (Field<std::uint32_t>(p + 38) >> 28) == 0xA;

        // Sizes over 4 GB are in an extra field, in this order.
        const std::uint8_t *x = p + 46 + name, *xe = x + extra;
        while(xe - x >= 4) {
            const std::size_t n = Field<std::uint16_t>(x + 2);
            if(static_cast<std::size_t>(xe - x) < 4 + n) break;
            if(Field<std::uint16_t>(x) == 1) {
                const std::uint8_t *v = x + 4, *ve = v + n;
                for(std::uint64_t *f : {&e.size, &e.packed, &e.offset})
                    if(*f == 0xFFFFFFFF && ve - v >= 8) { *f = Field<std::uint64_t>(v); v += 8; }
            }
            x += 4 + n;
        }
        at += 46 + name + extra + comment;
        if(e.name.empty() || e.name.back() == '/' || link) continue;
        out.push_back(std::move(e));
    }
    return true;
}

// The file being unpacked.
struct ZipStream::Unpacking {
    std::FILE    *out = nullptr;
    z_stream      z{};
    bool          inflating = false, ended = false;
    std::uint8_t  head[30];
    std::size_t   got = 0;         // of |head|
    std::uint64_t skip = 0;        // the rest of it: name and extra field
    std::uint64_t packed = 0, made = 0;  // so far
    std::uint32_t crc = 0;         // by the processor, with libnx
    std::uint8_t  last = 0;        // byte of the zip
    std::vector<std::uint8_t> to;

    ~Unpacking() { Close(); if(inflating) inflateEnd(&z); }
    bool Close() { const bool ok = !out || std::fclose(out) == 0; out = nullptr; return ok; }
};

ZipStream::~ZipStream() { delete now_; }

ZipStream::Answer ZipStream::Fail(Problem why, const std::string &text) {
    if(req_.http.cancel && req_.http.cancel()) return Answer::Canceled;
    problem_ = why;
    error_   = text;
    return Answer::Failed;
}

ZipStream::Answer ZipStream::Open() {
    pinx::net::StreamResult last;
    bool stop = false;
    const ZipRead read = [&](std::uint64_t at, void *to, std::size_t n) {
        for(int attempt = 0; !stop; ++attempt) {
            std::size_t got = 0;
            last = pinx::net::HttpStreamRange(req_.url, at, n, [&](const void *p, std::size_t m) {
                if(got + m > n) return false;
                std::memcpy(static_cast<std::uint8_t *>(to) + got, p, m);
                got += m;
                return true;
            }, req_.http);
            if(last.success && got == n) return true;
            stop = attempt >= kMaxRetries || !pinx::net::MayPass(last.problem, last.status_code);
            for(int ms = kRetryBaseMs << attempt; ms > 0 && !stop; ms -= 100) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                stop = req_.http.cancel && req_.http.cancel();
            }
        }
        return false;
    };
    const auto lost = [&] {
        if(req_.http.cancel && req_.http.cancel()) return Answer::Canceled;
        // Without parts there is still the whole file; anything else, it would find too.
        if(last.success || last.problem == Problem::Server || last.problem == Problem::None) return Answer::Unfit;
        return Fail(last.problem, last.error);
    };
    std::uint8_t magic[4];
    if(!read(0, magic, sizeof(magic))) return lost();
    size_ = last.whole;
    if(size_ == 0 || std::memcmp(magic, "PK\x03\x04", 4) != 0) return Answer::Unfit;
    std::string why;
    if(!ReadZip(read, size_, files_, why, &mark_)) return last.success ? Answer::Unfit : lost();

    std::sort(files_.begin(), files_.end(), [](const ZipEntry &a, const ZipEntry &b) { return a.offset < b.offset; });
    std::uint64_t from = 0;
    for(const auto &e : files_) {
        if(e.flags & 1 || (e.method != 0 && e.method != 8) || (e.method == 0 && e.packed != e.size)) return Answer::Unfit;
        if(e.offset < from || e.offset > size_ || e.packed > size_ - e.offset) return Answer::Unfit;
        from = e.offset + 30 + e.packed;
    }
    end_ = size_;
    return Answer::Ok;
}

std::uint64_t ZipStream::Missing(const std::vector<std::size_t> &wanted) {
    // What is in the folder is only of use when it came from this very zip.
    const std::string kept = pinx::app::ReadWhole(req_.state);
    const auto o = nlohmann::json::parse(kept.substr(0, kept.find('\n')), nullptr, false);
    const bool same = o.is_object() && o.value("url", "") == req_.url && o.value("edition", "") == req_.edition &&
                      o.value("size", std::uint64_t{0}) == size_ && o.value("mark", std::uint32_t{0}) == mark_;
    // Erased, and not only written over: a try that stops halfway leaves its own |state|, and
    // the next one would take for its own the files of the other zip that have the same size.
    stale_ = !same && R_FAILED(pinx::app::EraseFolder(req_.folder.substr(0, req_.folder.size() - 1)));
    std::uint64_t missing = 0;
    wanted_.clear();
    packed_done_ = packed_all_ = on_card_ = 0;
    for(const std::size_t i : wanted) {
        const ZipEntry &e = files_[i];
        packed_all_ += e.packed;
        struct stat st{};
        if(same && stat(PathOf(i).c_str(), &st) == 0 && static_cast<std::uint64_t>(st.st_size) == e.size) {
            packed_done_ += e.packed;
            on_card_     += e.size;
            continue;
        }
        wanted_.push_back(i);
        missing += e.size;
    }
    std::sort(wanted_.begin(), wanted_.end());
    if(!same) { std::remove(req_.state.c_str()); std::remove((req_.state + ".bak").c_str()); }
    return missing;
}

std::uint64_t ZipStream::Kept(const std::string &state) {
    const std::string kept = pinx::app::ReadWhole(state);
    const auto o = nlohmann::json::parse(kept.substr(0, kept.find('\n')), nullptr, false);
    return o.is_object() ? o.value("on_card", std::uint64_t{0}) : 0;
}

// |packed| bytes of the current file are done; of the last one, |bits| are still to be read.
void ZipStream::Save(std::uint64_t packed, unsigned bits, unsigned last) {
    saved_at_ = Now();
    nlohmann::json o = {{"url", req_.url}, {"edition", req_.edition}, {"size", size_}, {"mark", mark_}, {"on_card", on_card_ + (now_ ? now_->made : 0)}};
    std::string window;
    if(now_ && now_->out && packed > 0) {
        if(std::fflush(now_->out) != 0 || fsync(fileno(now_->out)) != 0) return;
        if(now_->inflating) {
            window.resize(kWindow);
            uInt n = kWindow;
            if(inflateGetDictionary(&now_->z, reinterpret_cast<Bytef *>(window.data()), &n) != Z_OK) return;
            window.resize(n);
        }
        o.update({{"file", wanted_[cur_]}, {"packed", packed}, {"head", 30 + Field<std::uint16_t>(now_->head + 26) + Field<std::uint16_t>(now_->head + 28)},
                  {"made", now_->made}, {"crc", now_->crc}, {"bits", bits}, {"last", last}});
    }
    pinx::app::WriteWhole(req_.state, o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n" + window);
}

void ZipStream::Weigh() const {
    const std::string kept = pinx::app::ReadWhole(req_.state);
    const auto line = kept.find('\n');
    auto o = nlohmann::json::parse(kept.substr(0, line), nullptr, false);
    if(!o.is_object() || line == std::string::npos) return;
    o["on_card"] = on_card_ + (now_ ? now_->made : 0);
    pinx::app::WriteWhole(req_.state, o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + kept.substr(line));
}

// Goes on in the middle of a file, when what the card has of it is what was unpacked.
void ZipStream::Resume() {
    const std::string kept = pinx::app::ReadWhole(req_.state);
    const auto line = kept.find('\n');
    const auto o = nlohmann::json::parse(kept.substr(0, line), nullptr, false);
    if(!o.is_object() || !o.contains("file") || cur_ >= wanted_.size() || o.value("file", std::size_t{0}) != wanted_[cur_]) return;
    const ZipEntry &e = Cur();
    const auto packed = o.value("packed", std::uint64_t{0}), made = o.value("made", std::uint64_t{0});
    const auto bits = o.value("bits", 0u), last = o.value("last", 0u);
    if(packed > e.packed || made > e.size || bits > 7) return;

    auto u = std::make_unique<Unpacking>();
    u->out = std::fopen(Partial(wanted_[cur_]).c_str(), "r+b");
    if(!u->out) return;
    std::vector<std::uint8_t> buf(kBuffer);
    for(std::uint64_t left = made; left > 0;) {
        if(req_.http.cancel && req_.http.cancel()) return;
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(left, buf.size()));
        if(std::fread(buf.data(), 1, n, u->out) != n) return;
        u->crc = crc32CalculateWithSeed(u->crc, buf.data(), n);
        left -= n;
    }
    if(u->crc != o.value("crc", std::uint32_t{0})) return;
    if(std::fseek(u->out, static_cast<long>(made), SEEK_SET) != 0) return;
    if(e.method == 8) {
        if(inflateInit2(&u->z, -MAX_WBITS) != Z_OK) return;
        u->inflating = true;
        u->to.resize(kBuffer);
        const std::string window = line == std::string::npos ? "" : kept.substr(line + 1);
        if(bits > 0 && inflatePrime(&u->z, static_cast<int>(bits), static_cast<int>(last >> (8 - bits))) != Z_OK) return;
        if(!window.empty() && inflateSetDictionary(&u->z, reinterpret_cast<const Bytef *>(window.data()), static_cast<uInt>(window.size())) != Z_OK) return;
    }
    std::setvbuf(u->out, nullptr, _IOFBF, 1024 * 1024);
    const auto head = o.value("head", std::uint64_t{30});
    u->got    = sizeof(u->head);
    std::memset(u->head, 0, sizeof(u->head));
    const std::uint16_t rest = static_cast<std::uint16_t>(head - 30);
    std::memcpy(u->head + 28, &rest, sizeof(rest));  // for the next Save()
    u->packed = packed;
    u->made   = made;
    u->last   = static_cast<std::uint8_t>(last);
    pos_      = e.offset + head + packed;
    now_      = u.release();
}

void ZipStream::Tell() const {
    if(req_.on_progress) req_.on_progress(packed_done_ + (now_ ? now_->packed : 0), packed_all_);
}

void ZipStream::Drop() {
    delete now_;
    now_ = nullptr;
}

bool ZipStream::Start() {
    const ZipEntry &e = Cur();
    if(!ReserveFile(Partial(wanted_[cur_]), e.size)) { problem_ = Problem::Storage; error_ = kNotWritten; return false; }
    now_->out = std::fopen(Partial(wanted_[cur_]).c_str(), e.size > 0xFFFFFFFFull && CanInstall() ? "r+b" : "wb");
    if(!now_->out) { problem_ = Problem::Storage; error_ = kNotWritten; return false; }
    std::setvbuf(now_->out, nullptr, _IOFBF, 1024 * 1024);
    if(e.method == 8) {
        if(inflateInit2(&now_->z, -MAX_WBITS) != Z_OK) { problem_ = Problem::Memory; error_ = "not enough memory"; return false; }
        now_->inflating = true;
        now_->to.resize(kBuffer);
    }
    return true;
}

bool ZipStream::Put(const std::uint8_t *p, std::size_t n) {
    now_->made += n;
    if(now_->made > Cur().size) { problem_ = Problem::Damaged; return false; }
    now_->crc = crc32CalculateWithSeed(now_->crc, p, n);
    if(std::fwrite(p, 1, n, now_->out) == n) return true;
    problem_ = Problem::Storage;
    error_   = kNotWritten;
    return false;
}

bool ZipStream::Finish() {
    const ZipEntry &e = Cur();
    const std::size_t i = wanted_[cur_];
    if(now_->made != e.size || now_->crc != e.crc) { problem_ = Problem::Damaged; return false; }
    bool ok = now_->Close();
    std::remove(PathOf(i).c_str());
    ok = ok && std::rename(Partial(i).c_str(), PathOf(i).c_str()) == 0;
    if(!ok) { problem_ = Problem::Storage; error_ = kNotWritten; return false; }
    packed_done_ += e.packed;
    on_card_     += e.size;
    again_ = false;
    Drop();
    ++cur_;
    if(Now() - saved_at_ > kSaveEvery) Save(0, 0, 0);
    return true;
}

bool ZipStream::Data(const std::uint8_t *p, std::size_t n) {
    const bool due = Now() - saved_at_ > kSaveEvery;
    Unpacking &u = *now_;
    if(!u.inflating) {
        if(!Put(p, n)) return false;
        u.packed += n;
        if(due) Save(u.packed, 0, 0);
        return true;
    }
    bool wait = due;
    u.z.next_in  = const_cast<Bytef *>(p);
    u.z.avail_in = static_cast<uInt>(n);
    int rc = Z_OK;
    do {
        u.z.next_out  = u.to.data();
        u.z.avail_out = static_cast<uInt>(u.to.size());
        rc = inflate(&u.z, wait ? Z_BLOCK : Z_NO_FLUSH);
        if(rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) { problem_ = Problem::Damaged; return false; }
        const std::size_t got = u.to.size() - u.z.avail_out;
        if(got > 0 && !Put(u.to.data(), got)) return false;
        // Between two blocks: only there can it be taken up again.
        if(wait && rc == Z_OK && (u.z.data_type & 128) && !(u.z.data_type & 64)) {
            const std::size_t used = n - u.z.avail_in;
            Save(u.packed + used, static_cast<unsigned>(u.z.data_type & 7), used > 0 ? p[used - 1] : u.last);
            wait = false;
        }
    } while(rc != Z_STREAM_END && (u.z.avail_in > 0 || u.z.avail_out == 0));
    u.packed += n;
    u.last    = p[n - 1];
    return true;
}

bool ZipStream::Feed(const std::uint8_t *p, std::size_t n) {
    while(n > 0) {
        if(cur_ >= wanted_.size()) { jump_ = true; return false; }
        const ZipEntry &e = Cur();
        std::size_t used = 0;
        if(!now_) {
            if(e.offset - pos_ > kGap) { jump_ = true; return false; }
            used = static_cast<std::size_t>(std::min<std::uint64_t>(e.offset - pos_, n));
            if(pos_ + used == e.offset) now_ = new Unpacking;
        } else if(now_->got < sizeof(now_->head)) {
            used = std::min(sizeof(now_->head) - now_->got, n);
            std::memcpy(now_->head + now_->got, p, used);
            now_->got += used;
            if(now_->got == sizeof(now_->head)) {
                if(Field<std::uint32_t>(now_->head) != 0x04034b50) { problem_ = Problem::Damaged; return false; }
                now_->skip = std::uint64_t{Field<std::uint16_t>(now_->head + 26)} + Field<std::uint16_t>(now_->head + 28);
                if(!Start()) return false;
            }
        } else if(now_->skip > 0) {
            used = static_cast<std::size_t>(std::min<std::uint64_t>(now_->skip, n));
            now_->skip -= used;
        } else {
            used = static_cast<std::size_t>(std::min<std::uint64_t>(e.packed - now_->packed, n));
            if(!Data(p, used)) return false;
        }
        p    += used;
        n    -= used;
        pos_ += used;
        if(now_ && now_->out && now_->skip == 0 && now_->packed == e.packed && !Finish()) return false;
    }
    Tell();
    return true;
}

// Where the wanted files that follow each other end.
std::uint64_t ZipStream::RunEnd() const {
    for(std::size_t i = cur_; i < wanted_.size(); ++i) {
        const std::uint64_t end = wanted_[i] + 1 < files_.size() ? files_[wanted_[i] + 1].offset : end_;
        if(i + 1 == wanted_.size() || files_[wanted_[i + 1]].offset - end > kGap) return end;
    }
    return end_;
}

ZipStream::Answer ZipStream::Run() {
    std::error_code ec;
    std::filesystem::create_directories(req_.folder.substr(0, req_.folder.size() - 1), ec);
    cur_ = 0;
    Resume();
    // Canceled while it read what is on the card: what was kept stays, to go on from there.
    if(!now_ && req_.http.cancel && req_.http.cancel() && std::filesystem::exists(req_.state, ec)) return Answer::Canceled;
    if(!now_) Save(0, 0, 0);  // from here on the folder has an owner
    else saved_at_ = Now();
    Tell();
    int attempt = 0;
    while(cur_ < wanted_.size()) {
        if(!now_) pos_ = Cur().offset;
        jump_    = false;
        problem_ = Problem::None;
        const std::uint64_t before = pos_;
        // Only up to the next gap: what is asked for ahead would be thrown away there.
        const std::uint64_t stop = RunEnd();
        // The network on a thread of its own: it goes on while this one unpacks and writes.
        pinx::net::StreamResult r;
        const RangeReader from = ReadAhead([&](std::uint64_t at, std::uint64_t n, std::function<bool(const void *, std::size_t)> fn) {
            r = pinx::net::HttpStreamParts(req_.url, at, n, std::move(fn), req_.http);
            return r.success;
        });
        from(pos_, stop - pos_, [this](const void *p, std::size_t n) { return Feed(static_cast<const std::uint8_t *>(p), n); });
        if(req_.http.cancel && req_.http.cancel()) return Answer::Canceled;
        if(jump_) { attempt = 0; continue; }
        if(problem_ == Problem::Damaged) {
            // Once more, from its beginning: the network may have been to blame.
            const std::string name = Cur().name;
            Drop();
            if(again_) return Fail(Problem::Damaged, "damaged file in the zip: " + name);
            again_ = true;
            continue;
        }
        if(problem_ != Problem::None) return Fail(problem_, error_);
        if(cur_ >= wanted_.size()) break;
        if(r.success && !now_ && pos_ > before && stop < end_) { attempt = 0; continue; }
        if(r.success) return Fail(Problem::Damaged, "the zip ended too soon");
        if(!pinx::net::MayPass(r.problem, r.status_code)) return Fail(r.problem == Problem::None ? Problem::Other : r.problem, r.error);
        if(pos_ > before) attempt = 0;
        else if(++attempt > kMaxRetries) return Fail(r.problem, r.error);
        for(int ms = kRetryBaseMs << std::max(0, attempt - 1); ms > 0; ms -= 100) {
            if(req_.http.cancel && req_.http.cancel()) return Answer::Canceled;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    return Answer::Ok;
}

}
