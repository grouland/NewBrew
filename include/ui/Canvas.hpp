#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <pu/Plutonium>

#include <ui/Motion.hpp>
#include <ui/TextEngine.hpp>
#include <ui/Theme.hpp>

namespace pinx::ui {

enum class Icon : s32 { Discover, Games, Ports, Search, Downloads, Settings, Check, Folder, Logo, Library, Homebrew, Themes, Expand, Collapse, Web, Bolt, EmptyLogo, Stores, Language, Update };

// The only element of the layout: the whole interface is painted from its
// OnRender. Plutonium's own Rectangle ignores the corner radius and its Image
// has neither tint nor clipping, so shapes, text and icons are drawn here.
//
// Shapes are triangles with a color per corner: smooth edges, gradients and
// rounded pictures without any mask. The frame is painted on a texture first,
// so Glass() can show what is behind it out of focus.
//
// Text textures and measured strings are cached; anything not used for a few
// seconds is dropped.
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
        void Bar(s32 x, s32 y, s32 w, s32 h, double ratio, bool alive = false);
        void Gradient(s32 x, s32 y, s32 w, s32 h, s32 radius, Color top, Color bottom);
        void FadeDown(s32 x, s32 y, s32 w, s32 h, Color c);  // from nothing to |c|
        void FadeRight(s32 x, s32 y, s32 w, s32 h, s32 radius, Color c);  // from |c| to nothing
        void Skeleton(s32 x, s32 y, s32 w, s32 h, s32 radius);  // something still loading

        // Focus: a thin line all around with a light running along it.
        void Focus(s32 x, s32 y, s32 w, s32 h, s32 radius, std::uint64_t moving = 0);  // |moving|: a name, for one that slides
        void Halo(s32 x, s32 y, s32 w, s32 h, s32 radius);  // breathing, for light buttons
        void Glare(s32 x, s32 y, s32 w, s32 h, s32 radius, double age);  // one pass of light
        void Shadow(s32 x, s32 y, s32 w, s32 h, s32 radius, s32 spread, float strength);

        // Frosted glass over the last Capture(). |light| 0..1 raises it for focus.
        void Glass(s32 x, s32 y, s32 w, s32 h, s32 radius, float light = 0);
        void Capture();       // takes what is painted so far, blurred
        void Veil(float t);   // the whole screen out of focus and darker, behind a panel

        // Draws |tex| filling the box (centered crop).
        void Image(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, float alpha = 1);
        // Same, coming out of nothing from the left side until |fade| (0..1) of the width.
        void ImageFadeLeft(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, float fade, float alpha);
        // A blurred cover lighting the screen from the top.
        void Ambient(SDL_Texture *tex, float alpha);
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

        void Clip(s32 x, s32 y, s32 w, s32 h);  // inside the current clip
        void Unclip();

        // Opacity, offset and scale around (cx, cy) for all that is drawn while
        // it lives.
        class Layer {
            public:
                Layer(Canvas &c, float alpha, float dx = 0, float dy = 0, float scale = 1, float cx = 0, float cy = 0);
                ~Layer();
                Layer(const Layer &) = delete;
                Layer &operator=(const Layer &) = delete;
            private:
                Canvas &c_;
        };

        // 0..1 following |on| in a fraction of a second, for each |id|.
        float Hot(std::uint64_t id, bool on);
        double HotAge(std::uint64_t id) const;  // seconds since it was turned on
        // Pressing A or touching: the focused button gives in for an instant.
        void  Press() { pressed_ = motion::Now(); }
        float PressScale() const;
        // Progress of the panel on top, set by MainLayout.
        void  SetEnter(float t) { enter_ = t; }
        float Enter() const { return enter_; }

    private:
        struct TextTex { SDL_Texture *tex = nullptr; s32 w = 0, h = 0; std::uint32_t used = 0; };
        struct FitItem { std::string text; std::uint32_t used = 0; };
        struct WrapItem { Wrapped value; std::uint32_t used = 0; };

        struct Transform { float s = 1, tx = 0, ty = 0, a = 1; };
        struct HotItem { float v = 0; double since = 0; bool on = false; std::uint32_t used = 0; };
        struct Edge { float x, y, nx, ny, at; };  // point, normal and 0..1 along the outline

        template <class F>
        void Fill(float x, float y, float w, float h, float radius, int cols, int rows, SDL_Texture *tex, SDL_FRect uv, F color);
        template <class F>
        void Outline(float x, float y, float w, float h, float radius, float from, float to, float soft, F alpha, Uint8 tone = 255);
        SDL_FRect Crop(SDL_Texture *tex, s32 w, s32 h) const;
        SDL_FRect OnScreen(s32 x, s32 y, s32 w, s32 h) const;
        void Flush(SDL_Texture *tex);
        void ApplyClip();

        const TextTex &Rendered(const std::string &s, s32 size);
        void Sweep();

        TextEngine    font_;
        DrawFn        draw_;
        std::uint32_t frame_    = 0;
        bool          released_ = false;

        std::unordered_map<std::string, TextTex>   texts_;
        std::unordered_map<std::string, FitItem>   fits_;
        std::unordered_map<std::string, WrapItem>  wraps_;
        std::unordered_map<std::uint64_t, HotItem> hot_;
        std::vector<Transform> layers_{1};
        std::vector<SDL_Rect>  clips_;
        std::vector<SDL_Vertex> vertices_;
        std::vector<int>        indices_;
        std::vector<Edge>       edges_;
        SDL_Texture  *scene_    = nullptr;
        SDL_Texture  *blur_[3]  = {};       // 480x270 and two of 240x135
        SDL_Texture  *glass_    = nullptr;  // the one with the result
        double        now_ = 0, dt_ = 0, pressed_ = -1;
        float         enter_ = 1;
        SDL_Texture  *icons_        = nullptr;
        bool          icons_loaded_ = false;
        std::string   slide_text_;
        std::uint32_t slide_start_  = 0;
        std::uint32_t slide_seen_   = 0;
};

}
