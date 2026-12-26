#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <switch.h>

// The shortcuts of a homebrew in the HOME menu. Each is a title of its own, which only
// opens an .nro: sphaira and other tools install them.
namespace pinx::install {

// The titles that open |nro| ("sdmc:/switch/x.nro"), with whatever arguments. Told by what
// is inside them, never by the name: whoever asks is going to erase them. One that cannot
// be read is left out. Looks into every title of the console: not for the UI thread.
std::vector<std::uint64_t> ForwardersOf(const std::string &nro);

Result RemoveForwarder(std::uint64_t id);

}
