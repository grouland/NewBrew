#pragma once

#include <cstdio>
#include <filesystem>
#include <string>

namespace pinx::app {

// What WriteWhole() left, also when it was stopped halfway. "" = nothing.
inline std::string ReadWhole(const std::string &path) {
    for(const std::string &p : {path, path + ".bak"}) {
        std::FILE *f = std::fopen(p.c_str(), "rb");
        if(f == nullptr) continue;
        std::string out;
        char part[4096];
        for(std::size_t n; (n = std::fread(part, 1, sizeof(part), f)) > 0;) out.append(part, n);
        std::fclose(f);
        return out;
    }
    return "";
}

// Writes a small file whole or not at all: a console that is turned off in the middle
// keeps the old one, under its name or with ".bak". False: nothing changed.
inline bool WriteWhole(const std::string &path, const std::string &text) {
    const std::string temp = path + ".tmp", old = path + ".bak";
    std::FILE *f = std::fopen(temp.c_str(), "wb");
    if(f == nullptr) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = std::fclose(f) == 0 && ok;
    std::error_code ec;
    if(ok) {
        // The card does not rename over a file that exists.
        const bool had = std::filesystem::exists(path, ec);
        if(had) {
            std::filesystem::remove(old, ec);
            std::filesystem::rename(path, old, ec);
        }
        if(!had || !ec) {
            std::filesystem::rename(temp, path, ec);
            if(!ec) return true;
            std::error_code undo;
            if(had) std::filesystem::rename(old, path, undo);
        }
    }
    std::filesystem::remove(temp, ec);
    return false;
}

}
