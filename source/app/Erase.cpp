#include <app/Erase.hpp>

#include <sys/stat.h>
#include <unistd.h>

namespace pinx::app {
namespace {

constexpr Result kNotFound = MAKERESULT(2, 1), kInUse = MAKERESULT(2, 7);

template<typename Erase>
Result Insist(const std::string &path, Erase erase) {
    Result rc = 0;
    for(int left = 5; left > 0; --left) {
        rc = erase();
        if(rc != kInUse) break;
        svcSleepThread(200'000'000);
    }
    if(rc == kNotFound) return 0;
    // Never said to be gone while it is there.
    struct stat st{};
    if(R_SUCCEEDED(rc) && stat(path.c_str(), &st) == 0) return MAKERESULT(Module_Libnx, LibnxError_IoError);
    return rc;
}

}

Result EraseFile(const std::string &path) {
    return Insist(path, [&]() -> Result {
        if(unlink(path.c_str()) == 0) return 0;
        const Result rc = fsdevGetLastResult();
        return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_IoError);
    });
}

Result EraseFolder(const std::string &path) {
    return Insist(path, [&] { return fsdevDeleteDirectoryRecursively(path.c_str()); });
}

}
