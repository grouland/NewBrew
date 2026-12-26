#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <switch/services/ncm.h>

#include <app/Problem.hpp>

namespace pinx::install {

using app::Problem;

struct InstallProgress {
    std::uint64_t bytes_done        = 0;
    std::uint64_t bytes_total       = 0;
};

using ProgressCallback = std::function<void(const InstallProgress &)>;

// What the user should know, said as soon as it is found out: the installation goes on.
struct InstallNotice {
    enum class Kind { Tickets, Firmware, NoBase, Older };
    Kind        kind;
    std::string need, have;  // system versions, for Firmware

    bool operator==(const InstallNotice &) const = default;
};

using NoticeCallback = std::function<void(const InstallNotice &)>;

struct InstallResult {
    bool          success = false;
    std::string   error_message;     // detail, in English
    Problem       problem = Problem::None;
};

struct InstallConfig {
    NcmStorageId dest_storage_id = NcmStorageId_SdCard;
    bool         ignore_req_fw   = true;
    // What is already in the console when it fails stays there, for the next try to go on
    // from it. Whoever turns it on drops it later: see Leftovers.
    bool         keep_parts      = false;
    // Where the console has no installer (an emulator): the package is written
    // here as an uncompressed |file_name|.nsp instead. Empty on a console.
    std::string  folder;
    std::string  file_name;
};

}
