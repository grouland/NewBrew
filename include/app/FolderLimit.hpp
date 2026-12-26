#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace pinx::app {

// Keeps a folder of files that can be had again under a size: when it is passed, the
// oldest ones go, until some room is left. Reads the folder, which takes time: only
// from a worker thread.
class FolderLimit {
    public:
        FolderLimit(std::string folder, std::uint64_t limit) : folder_(std::move(folder)), limit_(limit) {}
        void Added(std::uint64_t bytes);  // also with 0, to look at what is there

    private:
        const std::string   folder_;  // "sdmc:/..."
        const std::uint64_t limit_;
        std::mutex          mtx_;
        std::uint64_t       used_ = 0;
        bool                measured_ = false;
        void Trim();
};

}
