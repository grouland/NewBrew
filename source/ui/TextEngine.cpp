#include <ui/TextEngine.hpp>

#include <algorithm>

#include <ft2build.h>
#include FT_FREETYPE_H

namespace pinx::ui {
namespace {

// Next code point; malformed bytes come out as '?', one at a time.
u32 Decode(const std::string &s, std::size_t &i) {
    const auto c = static_cast<unsigned char>(s[i++]);
    if(c < 0x80) return c;
    const int extra = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC0 && c < 0xE0 ? 1 : 0;
    if(extra == 0 || i + extra > s.size()) return '?';
    u32 code = c & (0x3F >> extra);
    for(int k = 0; k < extra; ++k) {
        const auto d = static_cast<unsigned char>(s[i + k]);
        if((d & 0xC0) != 0x80) return '?';
        code = code << 6 | (d & 0x3F);
    }
    i += extra;
    return code;
}

}

bool TextEngine::Open() {
    if(tried_) return !faces_.empty();
    tried_ = true;
    if(FT_Init_FreeType(&lib_)) { lib_ = nullptr; return false; }
    for(u32 t = 0; t < PlSharedFontType_Total; ++t) {  // standard first, then symbols and Asian fonts
        PlFontData font{};
        FT_Face face = nullptr;
        if(R_FAILED(plGetSharedFontByType(&font, static_cast<PlSharedFontType>(t)))) continue;
        if(FT_New_Memory_Face(lib_, static_cast<const FT_Byte *>(font.address), static_cast<FT_Long>(font.size), 0, &face) == 0)
            faces_.push_back(face);
    }
    return !faces_.empty();
}

void TextEngine::Close() {
    for(FT_Face f : faces_) FT_Done_Face(f);
    faces_.clear();
    glyphs_.clear();
    if(lib_) FT_Done_FreeType(lib_);
    lib_   = nullptr;
    tried_ = true;
}

const TextEngine::Glyph &TextEngine::Get(u32 code, s32 size) {
    auto [it, fresh] = glyphs_.try_emplace({size, code});
    Glyph &g = it->second;
    if(!fresh) return g;
    for(FT_Face face : faces_) {
        const FT_UInt index = FT_Get_Char_Index(face, code);
        if(index == 0) continue;
        FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(size));
        if(FT_Load_Glyph(face, index, FT_LOAD_RENDER)) continue;
        const FT_GlyphSlot slot = face->glyph;
        g.left    = slot->bitmap_left;
        g.top     = slot->bitmap_top;
        g.advance = static_cast<s32>((slot->advance.x + 32) >> 6);
        if(slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
            g.w = static_cast<s32>(slot->bitmap.width);
            g.h = static_cast<s32>(slot->bitmap.rows);
            for(s32 y = 0; y < g.h; ++y) {
                const u8 *row = slot->bitmap.buffer + y * slot->bitmap.pitch;
                g.alpha.insert(g.alpha.end(), row, row + g.w);
            }
        }
        break;
    }
    return g;
}

s32 TextEngine::CapHeight(s32 size) { return Open() ? Get('H', size).top : 0; }

s32 TextEngine::Measure(const std::string &s, s32 size) {
    if(!Open()) return 0;
    s32 w = 0;
    for(std::size_t i = 0; i < s.size();) w += Get(Decode(s, i), size).advance;
    return w;
}

SDL_Surface *TextEngine::Render(const std::string &s, s32 size) {
    const s32 w = Measure(s, size) + 2, h = Ascent(size) + size / 2;  // 2 px for italics and rounding
    if(w <= 2 || w > 8192) return nullptr;
    SDL_Surface *out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if(!out) return nullptr;
    SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, 255, 255, 255, 0));
    s32 pen = 0;
    for(std::size_t i = 0; i < s.size();) {
        const Glyph &g = Get(Decode(s, i), size);
        for(s32 y = 0; y < g.h; ++y) {
            const s32 dy = Ascent(size) - g.top + y;
            if(dy < 0 || dy >= h) continue;
            auto *row = static_cast<u8 *>(out->pixels) + dy * out->pitch;
            for(s32 x = 0; x < g.w; ++x) {
                const s32 dx = pen + g.left + x;
                if(dx >= 0 && dx < w) row[dx * 4 + 3] = std::max(row[dx * 4 + 3], g.alpha[y * g.w + x]);
            }
        }
        pen += g.advance;
    }
    return out;
}

}
