#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <pu/Plutonium>

#include <ui/TextEngine.hpp>
#include <ui/Theme.hpp>

namespace pinx::ui {

enum class Icon : s32 { Discover, Games, Ports, Search, Downloads, Settings, Check, Folder, Logo };

// The only element of the layout: the whole interface is painted from its
// OnRender. Plutonium's own Rectangle ignores the corner radius and its Image
// has neither tint nor clipping, so shapes, text and icons are drawn here.
//
// Text textures, corner textures and measured strings are cached; anything not
// used for a few seconds is dropped.
class Canvas : public pu::ui::elm::Element {
    public:
        using Color  = pu::ui::Color;
        using DrawFn = std::function<void(Canvas &)>;

        explicit Canvas(DrawFn draw) : draw_(std::move(draw)) {}
        PU_SMART_CTOR(Canvas)
        ~Canvas() override = default;

        s32 GetX() override { return 0; }
        s32 GetY() override { return 0; }
        s32 GetWidth() override { return theme::kScreenW; }
        s32 GetHeight() override { return theme::kScreenH; }
        void OnRender(pu::ui::render::Renderer::Ref &drawer, const s32 x, const s32 y) override;
        void OnInput(const u64, const u64, const u64, const pu::ui::TouchPoint) override {}

        // Frees every texture. Must run before the renderer is finalized.
        void Release();

        void Rect(s32 x, s32 y, s32 w, s32 h, Color c);
        void RoundRect(s32 x, s32 y, s32 w, s32 h, s32 radius, Color c);
        // Focus outline around a w×h box: 4 px of light over a 4 px gap.
        void Focus(s32 x, s32 y, s32 w, s32 h, s32 radius, Color gap);
        void Bar(s32 x, s32 y, s32 w, s32 h, double ratio);

        // Draws |tex| filling the box (centered crop); |around| paints the corners.
        void Image(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, Color around);
        void DrawIcon(Icon icon, s32 x, s32 y, s32 size, Color c);

        // All text calls return the drawn width.
        s32 Text(s32 x, s32 y, const std::string &s, s32 size, Color c);
        s32 TextRight(s32 right, s32 y, const std::string &s, s32 size, Color c);
        s32 TextCenter(s32 x, s32 y, s32 w, s32 h, const std::string &s, s32 size, Color c);
        // One line, cut with "..." when wider than |w|.
        s32 TextFit(s32 x, s32 y, s32 w, const std::string &s, s32 size, Color c);
        // One line that slides when wider than |w|. Only one per frame (the focused name).
        s32 TextSlide(s32 x, s32 y, s32 w, const std::string &s, s32 size, Color c);
        // Wrapped text; returns the number of lines drawn.
        s32 TextWrap(s32 x, s32 y, s32 w, std::size_t max_lines, const std::string &s, s32 size, Color c);

        s32 Width(const std::string &s, s32 size);
        static s32 LineHeight(s32 size);
        const std::string &Fit(const std::string &s, s32 size, s32 w);
        struct Wrapped { std::vector<std::string> lines; bool cut = false; };
        const Wrapped &Wrap(const std::string &s, s32 size, s32 w, std::size_t max_lines);

        void Clip(s32 x, s32 y, s32 w, s32 h);
        void Unclip();

        std::uint32_t Frame() const { return frame_; }

    private:
        struct TextTex { SDL_Texture *tex = nullptr; s32 w = 0, h = 0; std::uint32_t used = 0; };
        struct FitItem { std::string text; std::uint32_t used = 0; };
        struct WrapItem { Wrapped value; std::uint32_t used = 0; };

        const TextTex &Rendered(const std::string &s, s32 size);
        SDL_Texture *Corner(s32 radius, bool inverse);
        void Corners(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, Color c);
        void Sweep();

        TextEngine    font_;
        DrawFn        draw_;
        std::uint32_t frame_    = 0;
        bool          released_ = false;

        std::unordered_map<std::string, TextTex>   texts_;
        std::unordered_map<std::string, FitItem>   fits_;
        std::unordered_map<std::string, WrapItem>  wraps_;
        std::unordered_map<s32, SDL_Texture *>     corners_;
        SDL_Texture  *icons_        = nullptr;
        bool          icons_loaded_ = false;
        std::string   slide_text_;
        std::uint32_t slide_start_  = 0;
        std::uint32_t slide_seen_   = 0;
};

}
