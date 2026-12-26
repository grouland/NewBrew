#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include <switch.h>

namespace pinx::install {

// Reads [offset, offset + size) of the package, in order, handing it over in pieces.
using RangeReader = std::function<bool(std::uint64_t offset, std::uint64_t size,
                                       std::function<bool(const void *, std::size_t)> write_fn)>;

// Blocks of memory going from one thread to another. Whoever writes waits when all are
// full, and whoever reads, when all are empty.
class BlockLine {
    public:
        static constexpr std::size_t kBlock = 1024 * 1024;
        explicit BlockLine(std::size_t blocks);

        // From the thread that fills it. False: the other one gave up.
        bool Write(const void *data, std::size_t size);
        bool End();   // hands over what is left; nothing more is written

        // From the thread that empties it. The block is valid until the next call;
        // nullptr after the last one.
        const std::vector<std::uint8_t> *Next();
        void GiveUp();

    private:
        std::mutex mtx_;
        std::condition_variable room_, news_;
        std::vector<std::vector<std::uint8_t>> blocks_;
        std::size_t first_ = 0, full_ = 0;  // a ring
        bool taken_ = false, ended_ = false, gave_up_ = false;

        bool Push(std::unique_lock<std::mutex> &lk);
};

// A thread of libnx with its own priority and core, which std::thread cannot choose.
class CoreThread {
    public:
        CoreThread() = default;
        ~CoreThread() { Join(); }
        CoreThread(const CoreThread &) = delete;
        CoreThread &operator=(const CoreThread &) = delete;

        bool Start(std::function<void()> run, int core);  // on another core if that one is not allowed
        void Join();

    private:
        std::function<void()> run_;
        Thread thread_{};
        bool   started_ = false;
};

// The same reader, but going ahead on its own thread while what it brought is used.
RangeReader ReadAhead(RangeReader from);

// Writes on its own thread, in large blocks and in order.
class WriteBehind {
    public:
        using Sink = std::function<bool(const std::uint8_t *, std::size_t)>;
        // |expected|: about how much there is to write; a small one needs no thread.
        WriteBehind(Sink sink, std::uint64_t expected);
        ~WriteBehind();

        bool Write(const std::uint8_t *data, std::size_t size);  // false: something was not written
        bool Finish();  // waits for all of it

    private:
        Sink       sink_;
        BlockLine  line_;
        CoreThread thread_;
        std::vector<std::uint8_t> small_;  // without the thread
        void Flush();
        bool       threaded_ = false, finished_ = false, ok_ = true;
};

}
