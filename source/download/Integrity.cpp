#include <download/Integrity.hpp>

#include <cstdio>
#include <vector>

#include <switch.h>

namespace pinx::download {

std::string Sha256File(const std::string &path, const std::function<bool()> &on_cancel) {
    std::FILE *fp = std::fopen(path.c_str(), "rb");
    if(fp == nullptr) return "";
    std::setvbuf(fp, nullptr, _IONBF, 0);  // straight to |buf|, in large reads

    // The one of libnx uses the instructions of the processor for it.
    Sha256Context ctx;
    sha256ContextCreate(&ctx);
    std::vector<unsigned char> buf(1024 * 1024);
    std::size_t n;
    while((n = std::fread(buf.data(), 1, buf.size(), fp)) > 0) {
        if(on_cancel && on_cancel()) { std::fclose(fp); return ""; }
        sha256ContextUpdate(&ctx, buf.data(), n);
    }
    const bool ok = std::ferror(fp) == 0;
    std::fclose(fp);
    if(!ok) return "";

    unsigned char out[SHA256_HASH_SIZE];
    sha256ContextGetHash(&ctx, out);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for(const unsigned char b : out) {
        hex.push_back(kHex[b >> 4]);
        hex.push_back(kHex[b & 0x0F]);
    }
    return hex;
}

}
