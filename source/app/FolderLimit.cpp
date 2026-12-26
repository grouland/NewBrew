#include <app/FolderLimit.hpp>

#include <algorithm>
#include <cstdio>
#include <vector>

#include <switch.h>

namespace pinx::app {
namespace {

struct Found { std::string name; std::uint64_t size = 0, time = 0; };

// The system reads this much from every path, whatever its length.
struct Path {
    char text[FS_MAX_PATH] = {};
    explicit Path(const std::string &s) { std::snprintf(text, sizeof(text), "%s", s.c_str()); }
};

// Straight from the file system: it lists the sizes, which the C library asks one by one.
std::vector<Found> List(FsFileSystem *fs, const std::string &folder) {
    std::vector<Found> out;
    FsDir dir;
    if(R_FAILED(fsFsOpenDirectory(fs, Path(folder).text, FsDirOpenMode_ReadFiles, &dir))) return out;
    std::vector<FsDirectoryEntry> some(32);
    s64 n = 0;
    while(R_SUCCEEDED(fsDirRead(&dir, &n, some.size(), some.data())) && n > 0)
        for(s64 i = 0; i < n; ++i) out.push_back({some[i].name, static_cast<std::uint64_t>(std::max<s64>(some[i].file_size, 0))});
    fsDirClose(&dir);
    return out;
}

}

void FolderLimit::Added(std::uint64_t bytes) {
    std::lock_guard<std::mutex> lk(mtx_);
    used_ += bytes;
    if(!measured_ || used_ > limit_) Trim();
}

void FolderLimit::Trim() {
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    if(fs == nullptr) return;
    const std::string folder = folder_.substr(folder_.find('/'));
    auto files = List(fs, folder);
    measured_ = true;
    used_ = 0;
    for(const auto &f : files) used_ += f.size;
    if(used_ <= limit_) return;
    for(auto &f : files) {
        FsTimeStampRaw time{};
        if(R_SUCCEEDED(fsFsGetFileTimeStampRaw(fs, Path(folder + "/" + f.name).text, &time)) && time.is_valid) f.time = time.modified;
    }
    std::sort(files.begin(), files.end(), [](const Found &a, const Found &b) { return a.time < b.time; });
    for(const auto &f : files) {
        if(used_ <= limit_ / 10 * 8) break;
        if(R_SUCCEEDED(fsFsDeleteFile(fs, Path(folder + "/" + f.name).text))) used_ -= f.size;
    }
}

}
