#include <switch.h>

#include <app/Erase.hpp>
#include <install/ArchiveInstaller.hpp>
#include <install/NcmWrapper.hpp>
#include <install/StreamInstallEngine.hpp>
#include <download/FsGuard.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

#include <archive.h>
#include <archive_entry.h>
#include <unistd.h>
#include <zlib.h>

namespace pinx::install {
namespace {

constexpr std::size_t   kChunk      = 512 * 1024;
constexpr std::uint64_t kMargin     = 64ull * 1024 * 1024;
constexpr const char   *kCard       = "sdmc:/";
constexpr const char   *kTempFolder = "sdmc:/switch/NewBrew/downloads/unpack";

std::string Lower(std::string s) {
    for(char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string ExtensionOf(const std::string &name) {
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos ? "" : Lower(name.substr(dot + 1));
}

bool IsPackage(const std::string &name) {
    const std::string e = ExtensionOf(name);
    return e == "nsp" || e == "nsz" || e == "xci" || e == "xcz";
}

struct File {
    std::FILE *f;
    File(const std::string &path, const char *mode) : f(std::fopen(path.c_str(), mode)) {}
    ~File() { Close(); }
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    bool Close() { const bool ok = !f || std::fclose(f) == 0; f = nullptr; return ok; }
    bool ReadAt(std::uint64_t at, void *to, std::size_t n) {
        return std::fseek(f, static_cast<long>(at), SEEK_SET) == 0 && std::fread(to, 1, n, f) == n;
    }
};

// ---- Zip ------------------------------------------------------------------------

struct ZipEntry {
    std::string   name;
    std::uint16_t method = 0, flags = 0;
    std::uint32_t crc = 0;
    std::uint64_t packed = 0, size = 0, offset = 0;
};

template <class T>
T Field(const std::uint8_t *p) { T v; std::memcpy(&v, p, sizeof(v)); return v; }

// Files of the central directory; folders and links are left out.
bool ReadZip(File &in, std::vector<ZipEntry> &out, std::string &error) {
    if(std::fseek(in.f, 0, SEEK_END) != 0) { error = "cannot read the archive"; return false; }
    const auto size = static_cast<std::uint64_t>(std::ftell(in.f));

    // The end record is followed only by a comment of up to 64 KB.
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(std::min<std::uint64_t>(size, 65557)));
    if(tail.size() < 22 || !in.ReadAt(size - tail.size(), tail.data(), tail.size())) { error = "not a valid zip"; return false; }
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
        if(!in.ReadAt(Field<std::uint64_t>(&tail[end - 12]), big, sizeof(big)) || Field<std::uint32_t>(big) != 0x06064b50) {
            error = "not a valid zip"; return false;
        }
        count = Field<std::uint64_t>(big + 32);
        bytes = Field<std::uint64_t>(big + 40);
        start = Field<std::uint64_t>(big + 48);
    }
    if(bytes > 64 * 1024 * 1024 || start > size || bytes > size - start) { error = "not a valid zip"; return false; }

    std::vector<std::uint8_t> dir(static_cast<std::size_t>(bytes));
    if(!in.ReadAt(start, dir.data(), dir.size())) { error = "cannot read the archive"; return false; }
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

using Sink = std::function<bool(const void *, std::size_t)>;  // false stops

// Unpacks one file, checking its size and CRC-32.
bool Unpack(File &in, const ZipEntry &e, const Sink &write, std::string &error) {
    if(e.flags & 1) { error = "the archive has a password"; return false; }
    if(e.method != 0 && e.method != 8) { error = "unsupported compression: " + e.name; return false; }
    std::uint8_t head[30];
    if(!in.ReadAt(e.offset, head, sizeof(head)) || Field<std::uint32_t>(head) != 0x04034b50) { error = "damaged zip: " + e.name; return false; }
    const std::uint64_t data = e.offset + 30 + Field<std::uint16_t>(head + 26) + Field<std::uint16_t>(head + 28);
    if(std::fseek(in.f, static_cast<long>(data), SEEK_SET) != 0) { error = "damaged zip: " + e.name; return false; }

    std::vector<std::uint8_t> from(kChunk), to(e.method == 8 ? kChunk : 0);
    std::uint64_t left = e.packed, made = 0;
    uLong crc = crc32(0, nullptr, 0);
    auto put = [&](const std::uint8_t *p, std::size_t n) {
        made += n;
        if(made > e.size) { error = "damaged zip: " + e.name; return false; }
        crc = crc32(crc, p, static_cast<uInt>(n));
        if(write(p, n)) return true;
        error = "could not write to the SD card";
        return false;
    };

    z_stream z{};
    if(e.method == 8 && inflateInit2(&z, -MAX_WBITS) != Z_OK) { error = "not enough memory"; return false; }
    bool ok = true;
    int  rc = Z_OK;
    while(ok && left > 0 && rc != Z_STREAM_END) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(left, from.size()));
        if(std::fread(from.data(), 1, n, in.f) != n) { error = "damaged zip: " + e.name; ok = false; break; }
        left -= n;
        if(e.method == 0) { ok = put(from.data(), n); continue; }
        z.next_in  = from.data();
        z.avail_in = static_cast<uInt>(n);
        do {
            z.next_out  = to.data();
            z.avail_out = static_cast<uInt>(to.size());
            rc = inflate(&z, Z_NO_FLUSH);
            if(rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) { error = "damaged zip: " + e.name; ok = false; break; }
            const std::size_t got = to.size() - z.avail_out;
            if(got > 0) ok = put(to.data(), got);
        } while(ok && rc != Z_STREAM_END && (z.avail_in > 0 || z.avail_out == 0));
    }
    if(e.method == 8) inflateEnd(&z);
    if(ok && (made != e.size || crc != e.crc)) { error = "damaged file in the zip: " + e.name; ok = false; }
    return ok;
}

// ---- Any archive ------------------------------------------------------------------

struct Item { std::string name; std::uint64_t size = 0; };

// Files only, no folders or links. A solid archive can only be read forward, so
// Unpack is called in the order of the list.
struct Reader {
    virtual ~Reader() = default;
    virtual bool List(std::vector<Item> &out, std::string &error) = 0;
    virtual bool Unpack(std::size_t index, const Sink &write, std::string &error) = 0;
    virtual void Close() = 0;
};

struct ZipReader : Reader {
    File in;
    std::vector<ZipEntry> files;
    explicit ZipReader(const std::string &path) : in(path, "rb") {}
    bool List(std::vector<Item> &out, std::string &error) override {
        if(!in.f) { error = "cannot open the archive"; return false; }
        if(!ReadZip(in, files, error)) return false;
        for(const auto &e : files) out.push_back({e.name, e.size});
        return true;
    }
    bool Unpack(std::size_t index, const Sink &write, std::string &error) override {
        return install::Unpack(in, files[index], write, error);
    }
    void Close() override { in.Close(); }
};

// RAR and 7z, through libarchive, which checks the CRC of each file.
struct LibReader : Reader {
    std::string path;
    struct archive *a = nullptr;
    std::size_t next = 0;  // index of the next file header

    explicit LibReader(const std::string &p) : path(p) {}
    ~LibReader() override { Close(); }
    void Close() override { if(a) archive_read_free(a); a = nullptr; }

    std::string Problem() const {
        const char *text = a ? archive_error_string(a) : nullptr;
        const std::string why = text ? text : "unknown error";
        const std::string low = Lower(why);
        if(low.find("encrypt") != std::string::npos || low.find("passphrase") != std::string::npos) return "the archive has a password";
        return "cannot unpack: " + why;
    }
    bool Open(std::string &error) {
        Close();
        next = 0;
        a = archive_read_new();
        if(!a) { error = "not enough memory"; return false; }
        archive_read_support_format_7zip(a);
        archive_read_support_format_rar(a);
        archive_read_support_format_rar5(a);
        if(archive_read_open_filename(a, path.c_str(), 256 * 1024) == ARCHIVE_OK) return true;
        error = Problem();
        return false;
    }
    // Next file, skipping folders and links; |entry| is null at the end.
    bool Next(struct archive_entry *&entry, std::string &error) {
        while(true) {
            const int rc = archive_read_next_header(a, &entry);
            if(rc == ARCHIVE_EOF) { entry = nullptr; return true; }
            if(rc != ARCHIVE_OK && rc != ARCHIVE_WARN) { error = Problem(); return false; }
            if(archive_entry_is_encrypted(entry)) { error = "the archive has a password"; return false; }
            const auto type = archive_entry_filetype(entry);  // 0: the archive does not say
            if((type == AE_IFREG || type == 0) && !archive_entry_hardlink(entry)) { ++next; return true; }
        }
    }
    static std::string NameOf(struct archive_entry *entry) {
        const char *p = archive_entry_pathname_utf8(entry);
        if(!p) p = archive_entry_pathname(entry);
        std::string name = p ? p : "";
        std::replace(name.begin(), name.end(), '\\', '/');
        return name;
    }
    bool List(std::vector<Item> &out, std::string &error) override {
        if(!Open(error)) return false;
        struct archive_entry *entry = nullptr;
        while(Next(entry, error)) {
            if(!entry) return Open(error);  // back to the start, to unpack
            const std::string name = NameOf(entry);
            if(name.empty() || !archive_entry_size_is_set(entry)) { error = "cannot read the names in the archive"; return false; }
            out.push_back({name, static_cast<std::uint64_t>(archive_entry_size(entry))});
        }
        return false;
    }
    bool Unpack(std::size_t index, const Sink &write, std::string &error) override {
        if(index < next && !Open(error)) return false;
        struct archive_entry *entry = nullptr;
        while(next <= index) {
            if(!Next(entry, error)) return false;
            if(!entry) { error = "damaged archive"; return false; }
        }
        const auto size = static_cast<std::uint64_t>(archive_entry_size(entry));
        const std::string name = NameOf(entry);
        std::vector<std::uint8_t> buf(kChunk);
        std::uint64_t made = 0;
        while(true) {
            const la_ssize_t n = archive_read_data(a, buf.data(), buf.size());
            if(n < 0) { error = Problem(); return false; }
            if(n == 0) break;
            made += static_cast<std::uint64_t>(n);
            if(made > size) break;
            if(!write(buf.data(), static_cast<std::size_t>(n))) { error = "could not write to the SD card"; return false; }
        }
        if(made == size) return true;
        error = "damaged file in the archive: " + name;
        return false;
    }
};

// By the content, not by the name: a .rar is often a renamed .zip.
std::unique_ptr<Reader> OpenArchive(const std::string &path) {
    char magic[4] = {};
    {
        File f(path, "rb");
        if(f.f) f.ReadAt(0, magic, sizeof(magic));
    }
    if(std::memcmp(magic, "Rar!", 4) == 0 || std::memcmp(magic, "7z\xBC\xAF", 4) == 0) return std::make_unique<LibReader>(path);
    return std::make_unique<ZipReader>(path);
}

// ---- Places in the SD card --------------------------------------------------------

}

// No way out of the folder, and nothing the card would read as another name.
bool SafePath(const std::string &path) {
    std::size_t from = 0;
    while(from <= path.size()) {
        std::size_t to = path.find('/', from);
        if(to == std::string::npos) to = path.size();
        const std::string part = path.substr(from, to - from);
        if(part.empty() || part.back() == '.' || part.back() == ' ') return false;
        for(std::size_t i = 0; i < part.size(); ++i) {
            const auto c = static_cast<unsigned char>(part[i]);
            if(c < 0x20 || std::strchr(":*?\"<>|", c)) return false;
            if(c == '~' && i + 1 < part.size() && std::isdigit(static_cast<unsigned char>(part[i + 1]))) return false;
        }
        from = to + 1;
    }
    return true;
}

// The system, the custom firmware and this app are never written over.
bool ProtectedPath(const std::string &path) {
    const std::string p = Lower(path);
    for(const char *d : {"nintendo/", "emummc/", "atmosphere/", "bootloader/", "sept/", "sxos/",
                         "switch/portnx/", "switch/newbrew/", "switch/portnx.nro", "switch/newbrew.nro"})
        if(p.rfind(d, 0) == 0) return true;
    return false;
}

// Part of a module of the custom firmware, also inside another folder. Its "exefs.nsp"
// is not a game.
bool SystemFile(const std::string &name) {
    return ProtectedPath(name) || Lower("/" + name).find("/atmosphere/") != std::string::npos;
}

// Files over 4 GB only fit a FAT32 card when created in parts by the system.
static bool Reserve(const std::string &path, std::uint64_t size) {
    std::remove(path.c_str());
    // An emulator would turn those parts into a folder, and needs none of this.
    if(size <= 0xFFFFFFFFull || !CanInstall()) return true;
    return R_SUCCEEDED(fsdevCreateFile(path.c_str(), 0, FsCreateOption_BigFile));
}

// Written aside and renamed: a failure never leaves half a file in place.
bool PlaceFile(const std::string &path, std::uint64_t size, const std::function<bool(const FileSink &)> &produce) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    const std::string tmp = path + ".nbtmp";
    bool ok = Reserve(tmp, size);
    if(ok) {
        File out(tmp, size > 0xFFFFFFFFull && CanInstall() ? "r+b" : "wb");
        ok = out.f && produce([&](const void *p, std::size_t n) { return std::fwrite(p, 1, n, out.f) == n; });
        ok = out.Close() && ok;
    }
    if(ok) {
        // The one that was there only goes away once the new one is in its place.
        const std::string old = path + ".nbold";
        std::remove(old.c_str());
        const bool had = std::rename(path.c_str(), old.c_str()) == 0;
        ok = std::rename(tmp.c_str(), path.c_str()) == 0;
        if(had) ok ? std::remove(old.c_str()) : std::rename(old.c_str(), path.c_str());
    }
    if(!ok) std::remove(tmp.c_str());
    return ok;
}

namespace {

// Name of the file without extension, as a folder.
std::string FolderName(const std::string &path) {
    std::string s = path.substr(path.find_last_of('/') + 1), out;
    s = s.substr(0, s.find_last_of('.'));
    for(std::size_t i = 0; i < s.size(); ++i) {
        if(s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else out += s[i];
    }
    for(char &c : out) if(static_cast<unsigned char>(c) < 0x20 || std::strchr("/\\:*?\"<>|~", c)) c = '_';
    while(!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    if(out.empty()) out = "homebrew";
    return ProtectedPath("switch/" + out + "/") ? out + "_" : out;
}

}

// ---- Worker -----------------------------------------------------------------------

static constexpr const char *kNotWritten = "could not write to the SD card";

bool ArchiveInstaller::Handles(const std::string &filename) {
    const std::string e = ExtensionOf(filename);
    return e == "zip" || e == "rar" || e == "7z" || e == "nro";
}

bool ArchiveInstaller::start(const Request &req) {
    bool expected = false;
    if(!busy.compare_exchange_strong(expected, true)) return false;
    if(worker.joinable()) worker.join();
    cancel_flag.store(false);
    done.store(0);
    total.store(0);
    part.store(0);
    parts.store(1);
    {
        std::lock_guard<std::mutex> lk(str_mtx);
        installed = false;
        problem   = Problem::None;
        notices.clear();
        where.clear();
        error.clear();
        warning.clear();
    }
    state.store(State::Unpacking);
    worker = std::thread(&ArchiveInstaller::run, this, req);
    return true;
}

void ArchiveInstaller::shutdown() {
    cancel_flag.store(true);
    if(worker.joinable()) worker.join();
}

ArchiveInstaller::Snapshot ArchiveInstaller::snapshot() const {
    Snapshot s;
    s.state = state.load();
    s.done  = done.load();
    s.total = total.load();
    s.part  = part.load();
    s.parts = parts.load();
    std::lock_guard<std::mutex> lk(str_mtx);
    s.installed = installed;
    s.where     = where;
    s.error     = error;
    s.warning   = warning;
    s.problem   = problem;
    s.notices   = notices;
    return s;
}

void ArchiveInstaller::Remove(const Request &req) {
    state.store(State::Cleaning);
    std::remove(req.path.c_str());
}

ArchiveInstaller::State ArchiveInstaller::Fail(const std::string &msg, Problem why) {
    if(cancel_flag.load()) return State::Canceled;
    std::lock_guard<std::mutex> lk(str_mtx);
    error   = msg;
    problem = why;
    return State::Failed;
}

void ArchiveInstaller::run(Request req) {
    pinx::app::EraseFolder(kTempFolder);  // of a run that died
    appletSetMediaPlaybackState(true);
    State end;
    try { end = ExtensionOf(req.path) == "nro" ? Homebrew(req) : Archive(req); }
    catch(const std::exception &e) { end = Fail(std::string("cannot unpack: ") + e.what(), Problem::Memory); }  // memory, for the most part
    appletSetMediaPlaybackState(false);
    pinx::app::EraseFolder(kTempFolder);
    state.store(end);
    busy.store(false);
}

ArchiveInstaller::State ArchiveInstaller::Homebrew(const Request &req) {
    File in(req.path, "rb");
    char magic[4] = {};
    if(!in.f || !in.ReadAt(0x10, magic, sizeof(magic)) || std::memcmp(magic, "NRO0", 4) != 0) return Fail("not a valid NRO", Problem::Format);
    std::fseek(in.f, 0, SEEK_END);
    const auto size = static_cast<std::uint64_t>(std::ftell(in.f));
    std::rewind(in.f);
    total.store(size);
    const std::uint64_t space = download::FreeBytes(kCard);
    if(space > 0 && space < size + kMargin) return Fail("not enough free space on the SD card", Problem::Space);

    const std::string name = FolderName(req.path), folder = "switch/" + name;
    std::vector<std::uint8_t> buf(kChunk);
    const bool ok = PlaceFile(kCard + folder + "/" + name + ".nro", size, [&](const Sink &write) {
        std::size_t n;
        while((n = std::fread(buf.data(), 1, buf.size(), in.f)) > 0) {
            if(cancel_flag.load() || !write(buf.data(), n)) return false;
            done.fetch_add(n);
        }
        return done.load() == size;
    });
    in.Close();
    if(!ok) return Fail(kNotWritten, Problem::Storage);
    {
        std::lock_guard<std::mutex> lk(str_mtx);
        installed = true;
        where     = folder;
    }
    if(req.remove_after) Remove(req);
    return State::Done;
}

ArchiveInstaller::State ArchiveInstaller::Archive(const Request &req) {
    std::string trouble;
    const auto why = [&] { return trouble == kNotWritten ? Problem::Storage : Problem::Damaged; };
    const std::unique_ptr<Reader> in = OpenArchive(req.path);
    std::vector<Item> files;
    if(!in->List(files, trouble)) return Fail(trouble, Problem::Damaged);

    auto fits = [&](std::uint64_t bytes) {  // measured each time: what is installed takes room
        const std::uint64_t space = download::FreeBytes(kCard);
        return space == 0 || space >= bytes + kMargin;
    };
    // In the order of the list only: see Reader.
    auto unpack = [&](const Item &e, const std::string &path) {
        const bool ok = PlaceFile(path, e.size, [&](const Sink &write) {
            return in->Unpack(static_cast<std::size_t>(&e - files.data()), [&](const void *p, std::size_t n) {
                if(cancel_flag.load() || !write(p, n)) return false;
                done.fetch_add(n);
                return true;
            }, trouble);
        });
        if(!ok && trouble.empty()) trouble = kNotWritten;
        return ok;
    };

    std::string top;  // folder that holds everything, with its slash
    for(std::size_t i = 0; i < files.size(); ++i) {
        const std::string t = files[i].name.substr(0, files[i].name.find('/') + 1);
        if(i == 0) top = t;
        else if(t != top) top.clear();
        if(top.empty()) break;
    }
    // What belongs to a homebrew: a port may bring its files and the package that opens it.
    auto loose = [&](const std::string &prefix) {
        return std::any_of(files.begin(), files.end(), [&](const auto &e) { return !IsPackage(e.name) && Lower(e.name).rfind(Lower(prefix), 0) == 0; });
    };
    const auto nro = std::find_if(files.begin(), files.end(), [](const auto &e) { return ExtensionOf(e.name) == "nro" && !SystemFile(e.name); });
    const bool homebrew = nro != files.end() || loose("switch/") || (!top.empty() && loose(top + "switch/"));

    // Packages: one at a time, so only the largest needs room to be unpacked.
    std::vector<const Item *> packages;
    for(const auto &e : files) if(IsPackage(e.name) && !SystemFile(e.name)) packages.push_back(&e);
    if(!packages.empty()) {
        // Saved in a folder, the package and what comes out of it are both there for a while.
        // An installation measures by itself what it still needs.
        const bool twice = !req.install_config.folder.empty();
        parts.store(static_cast<std::uint32_t>(packages.size() + (homebrew ? 1 : 0)));
        for(const Item *e : packages) {
            appletSetMediaPlaybackState(true);  // the end of an installation turns it off
            if(!fits(e->size * (twice ? 2 : 1))) return Fail("not enough free space on the SD card to unpack", Problem::Space);
            // Before the state: whoever reads in between sees the bar stand still.
            done.store(0);
            total.store(e->size);
            part.store(static_cast<std::uint32_t>(std::find(packages.begin(), packages.end(), e) - packages.begin()));
            state.store(State::Unpacking);
            const std::string temp = std::string(kTempFolder) + "/package." + ExtensionOf(e->name);
            if(!unpack(*e, temp)) return Fail(trouble, why());

            done.store(0);
            total.store(0);
            state.store(State::Installing);
            StreamInstallRequest sir;
            sir.url            = temp;
            sir.install_config = req.install_config;
            sir.on_notice = [this](const InstallNotice &n) {
                std::lock_guard<std::mutex> lk(str_mtx);
                if(std::find(notices.begin(), notices.end(), n) == notices.end()) notices.push_back(n);
            };
            const std::string inside = "/" + e->name;
            sir.install_config.file_name = FolderName(inside.substr(inside.find_last_of('/')));
            const InstallResult r = StreamInstallFromUrl(sir,
                [this](const InstallProgress &p) { done.store(p.bytes_done); total.store(p.bytes_total); },
                [this] { return cancel_flag.load(); });
            std::remove(temp.c_str());
            if(!r.success) return Fail(r.error_message, r.problem);
        }
        if(!homebrew) {
            in->Close();
            {
                std::lock_guard<std::mutex> lk(str_mtx);
                installed = true;
            }
            if(req.remove_after) Remove(req);
            return State::Done;
        }
        appletSetMediaPlaybackState(true);
        done.store(0);
        total.store(0);
        part.store(static_cast<std::uint32_t>(packages.size()));
        state.store(State::Unpacking);
    }

    // With the packages already in place, the item is done; the file stays for the rest.
    auto give_up = [&](const std::string &msg, Problem reason) {
        if(packages.empty() || cancel_flag.load()) return Fail(msg, reason);
        std::lock_guard<std::mutex> lk(str_mtx);
        installed = true;
        warning   = "the packages were installed, but not the other files: " + msg;
        return State::Done;
    };

    // Homebrew. |strip| leaves the names, |base| comes before them.
    std::string strip, base, folder;
    if(loose("switch/")) folder = "switch";
    else if(!top.empty() && loose(top + "switch/")) { strip = top; folder = "switch"; }
    else if(nro == files.end()) {  // nothing to install
        if(std::any_of(files.begin(), files.end(), [](const auto &e) { return SystemFile(e.name); })) {
            std::lock_guard<std::mutex> lk(str_mtx);
            warning = "it only has system folders, which are not unpacked; the file was kept";
        }
        return State::Done;
    }
    else if(!top.empty() && !ProtectedPath("switch/" + top)) { base = "switch/"; folder = base + top.substr(0, top.size() - 1); }
    else { folder = "switch/" + FolderName(req.path); base = folder + "/"; }

    struct Job { const Item *file; std::string path; };
    std::vector<Job> jobs;
    std::uint64_t bytes = 0;
    bool skipped = false;
    for(const auto &e : files) {
        if(!packages.empty() && IsPackage(e.name)) continue;  // already installed
        const std::string path = base + e.name.substr(strip.size());
        if(!SafePath(path)) return give_up("unsafe path in the archive: " + e.name, Problem::Damaged);
        if(path.find('/') == std::string::npos) continue;  // notes beside the folders
        if(ProtectedPath(path) || SystemFile(e.name)) { skipped = true; continue; }
        jobs.push_back({&e, path});
        bytes += e.size;
    }
    if(!fits(bytes)) return give_up("not enough free space on the SD card to unpack", Problem::Space);
    total.store(bytes);
    std::vector<std::string> fresh;  // files that were not there before
    for(const Job &j : jobs) {
        const std::string path = kCard + j.path;
        std::error_code ec;
        const bool existed = std::filesystem::exists(path, ec);
        if(!cancel_flag.load() && unpack(*j.file, path)) {
            if(!existed) fresh.push_back(path);
            continue;
        }
        for(const auto &f : fresh) std::remove(f.c_str());
        // Folders left empty, this one's included; the others refuse to go.
        fresh.push_back(path);
        for(const auto &f : fresh)
            for(auto dir = std::filesystem::path(f).parent_path(); dir.string().size() > std::strlen(kCard) + 7; dir = dir.parent_path())
                if(rmdir(dir.c_str()) != 0) break;
        return give_up(trouble, why());
    }
    in->Close();
    // It came with its own "switch": the folder of its app, when it is only one.
    if(folder == "switch") {
        std::string own;
        for(const Job &j : jobs) {
            if(ExtensionOf(j.path) != "nro") continue;
            const std::string parent = j.path.substr(0, j.path.find_last_of('/'));
            if(!own.empty() && own != parent) { own.clear(); break; }
            own = parent;
        }
        if(!own.empty()) folder = own;
    }
    {
        std::lock_guard<std::mutex> lk(str_mtx);
        installed = true;
        where     = folder;
        if(skipped) warning = "system folders in the archive were not unpacked; the file was kept";
    }
    if(req.remove_after && !skipped) Remove(req);
    return State::Done;
}

}
