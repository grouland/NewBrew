#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>

#include <catalog/GameMetadata.hpp>

namespace pinx::ui {

struct DetailMetadataResult {
    pinx::catalog::GameMetadata offline, online;
};

// One worker for the item open in Details. Changing items discards its result.
class DetailsMetadata {
public:
    ~DetailsMetadata() { Stop(); }
    void Start(std::uint64_t id, pinx::catalog::Language language);
    void Cancel();
    void Stop();
    std::optional<DetailMetadataResult> Take();

private:
    struct Request { std::uint64_t id, serial; pinx::catalog::Language language; };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    std::optional<Request> pending_;
    std::optional<DetailMetadataResult> ready_;
    std::atomic<std::uint64_t> serial_{0};
    bool stopping_ = false;

    void Run();
};

}
