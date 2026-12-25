#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <switch/services/ncm.h>

namespace pinx::install {

struct InstallProgress {
    std::uint64_t bytes_done        = 0;
    std::uint64_t bytes_total       = 0;
};

using ProgressCallback = std::function<void(const InstallProgress &)>;

struct InstallResult {
    bool          success = false;
    std::string   error_message;
    bool          no_space = false;  // why it failed: trying again is of use once there is room
    // Set when the install completed but something needs the user's attention,
    // such as a ticket that could not be imported.
    std::string   warning;
};

struct InstallConfig {
    NcmStorageId dest_storage_id = NcmStorageId_SdCard;
    bool         ignore_req_fw   = true;
    // Where the console has no installer (an emulator): the package is written
    // here as an uncompressed |file_name|.nsp instead. Empty on a console.
    std::string  folder;
    std::string  file_name;
};

}
