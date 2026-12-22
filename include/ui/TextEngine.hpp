#pragma once

#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <SDL2/SDL.h>
#include <switch.h>

typedef struct FT_LibraryRec_ *FT_Library;
typedef struct FT_FaceRec_    *FT_Face;

namespace pinx::ui {

// Lines of text from the console's shared fonts, straight from FreeType.
// Plutonium's renderer clips whatever rises above the font's nominal ascent,
// which turns "Â" into "Ä" and removes the accent of "Í" and "Ú".
class TextEngine {
    public:
        ~TextEngine() { Close(); }

        // White text over transparent pixels, or null when there is nothing to
        // draw. The baseline is always Ascent(size) pixels from the top.
        SDL_Surface *Render(const std::string &s, s32 size);
        s32 Measure(const std::string &s, s32 size);
        static s32 Ascent(s32 size) { return size * 5 / 4; }
        s32 CapHeight(s32 size);
        void Close();  // before the renderer closes the font service

    private:
        struct Glyph { s32 left = 0, top = 0, w = 0, h = 0, advance = 0; std::vector<u8> alpha; };

        FT_Library           lib_ = nullptr;
        std::vector<FT_Face> faces_;
        bool                 tried_ = false;
        std::map<std::tuple<s32, u32>, Glyph> glyphs_;

        bool Open();
        const Glyph &Get(u32 code, s32 size);
};

}
