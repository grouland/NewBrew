#include <install/Pipeline.hpp>

#include <algorithm>
#include <exception>

namespace pinx::install {
namespace {

constexpr std::size_t kStack = 256 * 1024;
constexpr int kPriority = 0x2D;  // over the one that unpacks, which never waits, and under the interface

// As an applet the app has a small part of the memory.
bool HasRoom() {
    static const bool room = [] {
        const auto type = appletGetAppletType();
        return type == AppletType_Application || type == AppletType_SystemApplication;
    }();
    return room;
}

std::size_t Blocks(std::uint64_t bytes, std::size_t most) {
    const std::uint64_t need = bytes / BlockLine::kBlock + 1;
    return static_cast<std::size_t>(std::clamp<std::uint64_t>(need, 2, HasRoom() ? most : most / 4));
}

}

// ---- BlockLine --------------------------------------------------------------------

BlockLine::BlockLine(std::size_t blocks) : blocks_(blocks) {
    // All of it now: on the other thread there would be no one to tell.
    for(auto &b : blocks_) b.reserve(kBlock);
}

bool BlockLine::Push(std::unique_lock<std::mutex> &lk) {
    ++full_;
    news_.notify_one();
    room_.wait(lk, [this] { return gave_up_ || full_ < blocks_.size(); });
    if(gave_up_) return false;
    blocks_[(first_ + full_) % blocks_.size()].clear();
    return true;
}

bool BlockLine::Write(const void *data, std::size_t size) {
    auto *from = static_cast<const std::uint8_t *>(data);
    std::unique_lock<std::mutex> lk(mtx_);
    while(size > 0) {
        if(gave_up_) return false;
        auto &block = blocks_[(first_ + full_) % blocks_.size()];
        lk.unlock();  // the block being filled is only of this thread
        const std::size_t n = std::min(size, kBlock - block.size());
        block.insert(block.end(), from, from + n);
        from += n;
        size -= n;
        lk.lock();
        if(block.size() == kBlock && !Push(lk)) return false;
    }
    return !gave_up_;
}

bool BlockLine::End() {
    std::unique_lock<std::mutex> lk(mtx_);
    // Push() always leaves a free block here.
    if(!gave_up_ && !blocks_[(first_ + full_) % blocks_.size()].empty()) ++full_;
    ended_ = true;
    news_.notify_one();
    return !gave_up_;
}

const std::vector<std::uint8_t> *BlockLine::Next() {
    std::unique_lock<std::mutex> lk(mtx_);
    if(taken_) {
        blocks_[first_].clear();
        first_ = (first_ + 1) % blocks_.size();
        --full_;
        taken_ = false;
        room_.notify_one();
    }
    news_.wait(lk, [this] { return full_ > 0 || ended_; });
    if(full_ == 0) return nullptr;
    taken_ = true;
    return &blocks_[first_];
}

void BlockLine::GiveUp() {
    std::lock_guard<std::mutex> lk(mtx_);
    gave_up_ = true;
    room_.notify_one();
}

// ---- CoreThread -------------------------------------------------------------------

bool CoreThread::Start(std::function<void()> run, int core) {
    run_ = std::move(run);
    const auto entry = [](void *self) { static_cast<CoreThread *>(self)->run_(); };
    for(const int c : {core, -2}) {
        if(R_FAILED(threadCreate(&thread_, entry, this, nullptr, kStack, kPriority, c))) continue;
        started_ = R_SUCCEEDED(threadStart(&thread_));
        if(started_) return true;
        threadClose(&thread_);
    }
    return false;
}

void CoreThread::Join() {
    if(!started_) return;
    threadWaitForExit(&thread_);
    threadClose(&thread_);
    started_ = false;
}

// ---- The two ends -----------------------------------------------------------------

RangeReader ReadAhead(RangeReader from) {
    return [from](std::uint64_t offset, std::uint64_t size, std::function<bool(const void *, std::size_t)> write_fn) {
        if(size <= BlockLine::kBlock) return from(offset, size, write_fn);
        BlockLine line(Blocks(size, 24));
        bool read = false, used = true;
        CoreThread thread;
        const bool apart = thread.Start([&] {
            // An exception here would end the app.
            try { read = from(offset, size, [&](const void *d, std::size_t n) { return line.Write(d, n); }); }
            catch(const std::exception &) { read = false; }
            line.End();
        }, 1);
        if(!apart) return from(offset, size, write_fn);
        // Whatever this throws, the thread must be over before |line| goes away.
        struct Leave { BlockLine &line; CoreThread &thread; ~Leave() { line.GiveUp(); thread.Join(); } } leave{line, thread};
        while(used) {
            const auto *block = line.Next();
            if(!block) break;
            used = write_fn(block->data(), block->size());
        }
        if(!used) line.GiveUp();
        thread.Join();
        return read && used;
    };
}

WriteBehind::WriteBehind(Sink sink, std::uint64_t expected)
    : sink_(std::move(sink)), line_(Blocks(expected, 12)) {
    if(expected <= BlockLine::kBlock) return;
    threaded_ = thread_.Start([this] {
        while(const auto *block = line_.Next()) {
            if(sink_(block->data(), block->size())) continue;
            ok_ = false;  // read by the other thread after this one is over
            line_.GiveUp();
            return;
        }
    }, 2);
}

WriteBehind::~WriteBehind() { Finish(); }

bool WriteBehind::Write(const std::uint8_t *data, std::size_t size) {
    if(finished_) return false;
    if(threaded_) return line_.Write(data, size);
    while(size > 0 && ok_) {
        const std::size_t n = std::min(size, BlockLine::kBlock - small_.size());
        small_.insert(small_.end(), data, data + n);
        data += n;
        size -= n;
        if(small_.size() == BlockLine::kBlock) Flush();
    }
    return ok_;
}

void WriteBehind::Flush() {
    if(!small_.empty()) ok_ = ok_ && sink_(small_.data(), small_.size());
    small_.clear();
}

bool WriteBehind::Finish() {
    if(!finished_) {
        finished_ = true;
        line_.End();
        thread_.Join();
        Flush();
    }
    return ok_;
}

}
