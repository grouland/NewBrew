#pragma once

#include <string>

namespace pinx::app {

// What a homebrew (.nro) says about itself, as hbmenu shows it.
struct NroInfo {
    std::string name, author, version;  // empty when it does not say
    bool        icon = false;
};

bool ReadNro(const std::string &path, NroInfo &out);  // false: not an .nro
bool WholeNro(const std::string &path);              // nothing it says it has is missing
std::string ReadNroIcon(const std::string &path);     // the image; "" without one
std::string ReadNroNacp(const std::string &path);     // its NacpStruct; "" without one

}
