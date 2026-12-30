#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <app/Problem.hpp>
#include <net/HttpClient.hpp>

namespace pinx::install {

struct ZipEntry {
    std::string   name;
    std::uint16_t method = 0, flags = 0;
    std::uint32_t crc = 0;
    std::uint64_t packed = 0, size = 0, offset = 0;
};

// Files of the central directory; folders and links are left out. |read| brings a piece
// of the zip, from the card or from the network. |mark| changes when the directory does.
using ZipRead = std::function<bool(std::uint64_t at, void *to, std::size_t n)>;
bool ReadZip(const ZipRead &read, std::uint64_t size, std::vector<ZipEntry> &out, std::string &error, std::uint32_t *mark = nullptr);

// A zip that is unpacked while it arrives, without being saved: its directory, at the end,
// is asked for first, and then the files come in the order they have in it. Each goes to
// |folder| under its number, and only the caller puts them in place, with all of them there.
//
// It goes on after a network that dropped, in memory, and after the app was closed: |state|
// keeps, every few seconds, how far the file being unpacked was.
class ZipStream {
    public:
        struct Request {
            std::string url, edition;      // another edition starts over
            std::string state, folder;     // the folder with its slash
            pinx::net::HttpOptions http;   // its |cancel| is asked all the time
            std::function<void(std::uint64_t done, std::uint64_t total)> on_progress;  // of the zip
        };
        enum class Answer { Ok, Unfit, Failed, Canceled };

        explicit ZipStream(Request req) : req_(std::move(req)) {}
        ~ZipStream();
        ZipStream(const ZipStream &) = delete;
        ZipStream &operator=(const ZipStream &) = delete;

        // Unfit: this server or this zip needs the whole file, saved.
        Answer Open();
        const std::vector<ZipEntry> &Files() const { return files_; }  // by position in the zip

        // The ones of |wanted|, from Files().
        std::uint64_t Missing(const std::vector<std::size_t> &wanted);  // bytes still to be written; before Fetch()
        Answer Fetch() { const Answer a = stale_ ? Fail(pinx::app::Problem::Storage, "could not clear what another zip left") : Run(); if(a != Answer::Ok) Weigh(); return a; }
        std::string PathOf(std::size_t file) const { return req_.folder + std::to_string(file); }

        const std::string &Error() const { return error_; }
        pinx::app::Problem Why() const { return problem_; }

        // Bytes on the card, as |state| tells; 0 when it is not there.
        static std::uint64_t Kept(const std::string &state);

    private:
        struct Unpacking;

        Request                  req_;
        std::vector<ZipEntry>    files_;
        std::vector<std::size_t> wanted_;     // still missing, in order
        std::size_t              cur_ = 0;    // in |wanted_|
        std::uint64_t            size_ = 0, end_ = 0;  // of the zip; where its files end
        std::uint64_t            pos_ = 0;    // next byte of the zip
        std::uint64_t            packed_done_ = 0, packed_all_ = 0, on_card_ = 0;
        std::uint32_t            mark_ = 0;
        bool                     again_ = false;  // the file being unpacked came damaged once
        bool                     stale_ = false;  // what is in the folder is of another zip, and could not be erased
        bool                     jump_ = false;   // what comes next is far ahead
        double                   saved_at_ = 0;
        Unpacking               *now_ = nullptr;
        std::string              error_;
        pinx::app::Problem       problem_ = pinx::app::Problem::None;

        const ZipEntry &Cur() const { return files_[wanted_[cur_]]; }
        std::string Partial(std::size_t file) const { return PathOf(file) + ".part"; }
        Answer Run();
        std::uint64_t RunEnd() const;
        void Weigh() const;  // how much is on the card, for who stops halfway
        Answer Fail(pinx::app::Problem why, const std::string &text);
        bool Feed(const std::uint8_t *p, std::size_t n);  // false: stop, see |jump_| and |problem_|
        bool Data(const std::uint8_t *p, std::size_t n);
        bool Put(const std::uint8_t *p, std::size_t n);
        bool Start();
        bool Finish();
        void Drop();
        void Save(std::uint64_t packed, unsigned bits, unsigned last);
        void Resume();
        void Tell() const;
};

}
