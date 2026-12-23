#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <install/NszDecompressor.hpp>

namespace pinx::install {

// Many ports are only a carrier: when opened, they copy romfs:/switch to the card,
// install romfs:/forwarder.nsp and start it. An emulator has no installer and stops
// there. This does the same work beforehand, so what is listed is the game itself.
enum class PortResult { NotAPort, Done, Failed };

// |package| is the saved NSP and |nca_offset| where its program NCA begins, with
// the |sections| its NCZ brought: they hold the keys. On Done the game is in
// sdmc:/switch and |shortcut| was written.
PortResult UnpackPort(const std::string &package, std::uint64_t nca_offset, const std::vector<NczSectionEntry> &sections,
                      const std::string &shortcut, const std::function<bool()> &stop, std::string &error);

}
