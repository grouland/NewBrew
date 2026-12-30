#include <ui/Canvas.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace pinx::ui {
namespace {

constexpr s32 kIconTile = 96;
constexpr std::uint32_t kKeepFrames = 240;

SDL_Renderer *R() { return pu::ui::render::GetMainRenderer(); }

std::size_t Utf8Next(const std::string &s, std::size_t i) {
    ++i;
    while(i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    return i;
}

// Longest prefix of |s|, on a character boundary, that fits in |w| with |suffix|.
std::size_t FitPrefix(TextEngine &font, const std::string &s, s32 size, s32 w, const char *suffix) {
    std::vector<std::size_t> cuts{0};
    for(std::size_t i = 0; i < s.size();) cuts.push_back(i = Utf8Next(s, i));
    std::size_t lo = 0, hi = cuts.size() - 1;
    while(lo < hi) {
        const std::size_t mid = (lo + hi + 1) / 2;
        if(font.Measure(s.substr(0, cuts[mid]) + suffix, size) <= w) lo = mid;
        else hi = mid - 1;
    }
    return cuts[lo];
}

std::string Key(const std::string &s, s32 size, s32 w = 0, std::size_t n = 0) {
    return std::to_string(size) + '|' + std::to_string(w) + '|' + std::to_string(n) + '|' + s;
}

}

void Canvas::OnRender(pu::ui::render::Renderer::Ref &, const s32, const s32) {
    if(released_) return;
    ++frame_;
    const double now = motion::Now();
    dt_  = std::min(now - now_, 0.1);
    now_ = now;

    auto target = [](int w, int h) {
        SDL_Texture *t = SDL_CreateTexture(R(), SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w, h);
        if(t) SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
        return t;
    };
    if(frame_ == 1) {
        scene_ = target(theme::kScreenW, theme::kScreenH);
        for(int i = 0; i < 3; ++i) blur_[i] = i == 0 ? target(480, 270) : target(240, 135);
    }

    // Without the texture the interface still works, with plain glass.
    SDL_Texture *before = SDL_GetRenderTarget(R());
    if(scene_) SDL_SetRenderTarget(R(), scene_);
    SDL_SetRenderDrawColor(R(), 0, 0, 0, 255);
    if(scene_) SDL_RenderClear(R());
    draw_(*this);
    if(scene_) {
        SDL_SetRenderTarget(R(), before);
        SDL_SetTextureBlendMode(scene_, SDL_BLENDMODE_NONE);
        SDL_RenderCopy(R(), scene_, nullptr, nullptr);
    }
    if(frame_ % 60 == 0) Sweep();
}

void Canvas::Sweep() {
    for(auto it = texts_.begin(); it != texts_.end();) {
        if(frame_ - it->second.used > kKeepFrames) {
            if(it->second.tex) SDL_DestroyTexture(it->second.tex);
            it = texts_.erase(it);
        } else ++it;
    }
    std::erase_if(fits_,  [this](const auto &kv) { return frame_ - kv.second.used > kKeepFrames; });
    std::erase_if(hot_,   [this](const auto &kv) { return frame_ - kv.second.used > 2; });
    std::erase_if(wraps_, [this](const auto &kv) { return frame_ - kv.second.used > kKeepFrames; });
}

void Canvas::Release() {
    released_ = true;
    for(auto &[k, t] : texts_) if(t.tex) SDL_DestroyTexture(t.tex);
    for(SDL_Texture *t : {scene_, blur_[0], blur_[1], blur_[2]}) if(t) SDL_DestroyTexture(t);
    if(icons_) SDL_DestroyTexture(icons_);
    texts_.clear();
    scene_ = glass_ = nullptr;
    icons_ = nullptr;
    font_.Close();
}

// ---- Layers -------------------------------------------------------------------

Canvas::Layer::Layer(Canvas &c, float alpha, float dx, float dy, float scale, float cx, float cy) : c_(c) {
    const Transform &o = c.layers_.back();
    Transform n;
    n.a  = o.a * std::clamp(alpha, 0.0f, 1.0f);
    n.s  = o.s * scale;
    n.tx = o.s * (cx * (1 - scale) + dx) + o.tx;
    n.ty = o.s * (cy * (1 - scale) + dy) + o.ty;
    // Whole pixels keep the text sharp while something only moves.
    if(n.s == 1) { n.tx = std::round(n.tx); n.ty = std::round(n.ty); }
    c.layers_.push_back(n);
}
Canvas::Layer::~Layer() { c_.layers_.pop_back(); }

void Canvas::Clip(s32 x, s32 y, s32 w, s32 h) {
    const Transform &l = layers_.back();
    SDL_Rect r{static_cast<int>(std::floor(x * l.s + l.tx)), static_cast<int>(std::floor(y * l.s + l.ty)),
               static_cast<int>(std::ceil(w * l.s)), static_cast<int>(std::ceil(h * l.s))};
    if(!clips_.empty()) {
        SDL_Rect both;
        if(!SDL_IntersectRect(&clips_.back(), &r, &both)) both = {0, 0, 1, 1};
        r = both;
    }
    clips_.push_back(r);
    ApplyClip();
}

void Canvas::Unclip() {
    if(!clips_.empty()) clips_.pop_back();
    ApplyClip();
}

void Canvas::ApplyClip() { SDL_RenderSetClipRect(R(), clips_.empty() ? nullptr : &clips_.back()); }

float Canvas::Hot(std::uint64_t id, bool on) {
    auto it = hot_.find(id);
    if(it == hot_.end()) {
        if(!on) return 0;
        it = hot_.emplace(id, HotItem{}).first;
    }
    HotItem &i = it->second;
    // Off screen for a while: starts over.
    if(frame_ - i.used > 2) i = HotItem{};
    if(on && !i.on) i.since = now_;
    i.on = on;
    if(i.used != frame_) i.v = std::clamp(i.v + static_cast<float>(dt_ / 0.28) * (on ? 1 : -1), 0.0f, 1.0f);
    i.used = frame_;
    return on ? motion::EaseOut(i.v) : motion::EaseInOut(i.v);
}

double Canvas::HotAge(std::uint64_t id) const {
    const auto it = hot_.find(id);
    return it == hot_.end() || !it->second.on ? -1 : now_ - it->second.since;
}

float Canvas::PressScale() const {
    const double t = (now_ - pressed_) / 0.18;
    return pressed_ < 0 || t >= 1 ? 1 : 1 - 0.05f * static_cast<float>(std::sin(t * M_PI));
}

// ---- Shapes -------------------------------------------------------------------

namespace {

constexpr SDL_FRect kNoUv{0, 0, 0, 0};
int CornerSteps(float radius) { return std::clamp(static_cast<int>(radius / 3), 3, 12); }
Uint8 Byte(float v) { return static_cast<Uint8>(std::clamp(v, 0.0f, 255.0f)); }
pu::ui::Color White(float alpha) { return {255, 255, 255, Byte(alpha * 255)}; }

}

void Canvas::Flush(SDL_Texture *tex) {
    if(!indices_.empty()) {
        SDL_SetRenderDrawBlendMode(R(), SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(R(), tex, vertices_.data(), static_cast<int>(vertices_.size()), indices_.data(), static_cast<int>(indices_.size()));
    }
    vertices_.clear();
    indices_.clear();
}

// A rounded box cut in rows and columns, |color| given for each corner as 0..1
// of the box. The last half pixel fades out, which smooths the edge.
template <class F>
void Canvas::Fill(float x, float y, float w, float h, float radius, int cols, int rows, SDL_Texture *tex, SDL_FRect uv, F color) {
    const Transform &l = layers_.back();
    if(w <= 0 || h <= 0 || l.a < 0.004f) return;
    radius = std::min({radius, w / 2, h / 2});

    auto put = [&](float px, float py, float alpha) {
        const float fx = std::clamp((px - x) / w, 0.0f, 1.0f), fy = std::clamp((py - y) / h, 0.0f, 1.0f);
        const Color c = color(fx, fy);
        vertices_.push_back({{px * l.s + l.tx, py * l.s + l.ty}, {c.r, c.g, c.b, Byte(c.a * l.a * alpha)},
                             {std::clamp(uv.x + uv.w * fx, 0.0f, 1.0f), std::clamp(uv.y + uv.h * fy, 0.0f, 1.0f)}});  // SDL refuses the whole shape otherwise
    };
    auto row = [&](float py, float left) {
        const int at = static_cast<int>(vertices_.size());
        for(int i = 0; i <= cols; ++i) put(x + left + (w - 2 * left) * static_cast<float>(i) / static_cast<float>(cols), py, 1);
        if(at == 0) return;
        for(int i = 0; i < cols; ++i) {
            const int a = at - cols - 1 + i, b = at + i;
            indices_.insert(indices_.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    };

    if(radius < 1) {
        for(int i = 0; i <= rows; ++i) row(y + h * static_cast<float>(i) / static_cast<float>(rows), 0);
        Flush(tex);
        return;
    }
    const int   n = CornerSteps(radius * l.s);
    const float in = radius - 0.5f;
    auto arc = [&](int i) { return static_cast<float>(M_PI) / 2 * static_cast<float>(i) / static_cast<float>(n); };
    for(int i = 0; i <= n; ++i) row(y + radius - in * std::cos(arc(i)), radius - in * std::sin(arc(i)));
    for(int i = 1; i < rows; ++i) row(y + radius + (h - 2 * radius) * static_cast<float>(i) / static_cast<float>(rows), 0.5f);
    for(int i = n; i >= 0; --i) row(y + h - radius + in * std::cos(arc(i)), radius - in * std::sin(arc(i)));

    // The fading border.
    const int first = static_cast<int>(vertices_.size());
    const float cx[] = {x + w - radius, x + w - radius, x + radius, x + radius}, cy[] = {y + radius, y + h - radius, y + h - radius, y + radius};
    for(int k = 0; k < 4; ++k) for(int i = 0; i <= n; ++i) {
        const float a = static_cast<float>(M_PI) / 2 * static_cast<float>(k - 1) + arc(i);
        put(cx[k] + in * std::cos(a), cy[k] + in * std::sin(a), 1);
        put(cx[k] + (in + 1) * std::cos(a), cy[k] + (in + 1) * std::sin(a), 0);
    }
    const int points = 4 * (n + 1);
    for(int i = 0; i < points; ++i) {
        const int a = first + 2 * i, b = first + 2 * ((i + 1) % points);
        indices_.insert(indices_.end(), {a, a + 1, b, a + 1, b + 1, b});
    }
    Flush(tex);
}

// A line around a rounded box, between |from| and |to| pixels outside of
// it, losing itself over |soft| more; |tone| goes from black to white. |alpha| receives 0..1 along the outline.
template <class F>
void Canvas::Outline(float x, float y, float w, float h, float radius, float from, float to, float soft, F alpha, Uint8 tone) {
    const Transform &l = layers_.back();
    if(w <= 0 || h <= 0 || l.a < 0.004f) return;
    radius = std::max(1.0f, std::min({radius, w / 2, h / 2}));
    const int n = CornerSteps(radius * l.s);
    const float cx[] = {x + w - radius, x + w - radius, x + radius, x + radius}, cy[] = {y + radius, y + h - radius, y + h - radius, y + radius};
    const float side[] = {h - 2 * radius, w - 2 * radius, h - 2 * radius, w - 2 * radius};
    const float quarter = static_cast<float>(M_PI) / 2 * radius, total = 2 * (w + h) - 8 * radius + 4 * quarter;

    edges_.clear();
    float at = 0;
    for(int k = 0; k < 4; ++k) {
        for(int i = 0; i <= n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n), a = static_cast<float>(M_PI) / 2 * (static_cast<float>(k - 1) + t);
            const float nx = std::cos(a), ny = std::sin(a);
            edges_.push_back({cx[k] + radius * nx, cy[k] + radius * ny, nx, ny, (at + quarter * t) / total});
        }
        at += quarter;
        // Straight sides in pieces, so the light can end in the middle of one.
        const Edge e = edges_.back();
        const int  pieces = std::max(1, static_cast<int>(side[k] / 40));
        for(int i = 1; i < pieces; ++i) {
            const float d = side[k] * static_cast<float>(i) / static_cast<float>(pieces);
            edges_.push_back({e.x - e.ny * d, e.y + e.nx * d, e.nx, e.ny, (at + d) / total});
        }
        at += side[k];
    }
    const float off[] = {from - 0.75f, from, to, to + soft}, level[] = {0, 1, 1, 0};
    for(const Edge &e : edges_) {
        const float a = alpha(e.at) * l.a;
        for(int i = 0; i < 4; ++i)
            vertices_.push_back({{(e.x + e.nx * off[i]) * l.s + l.tx, (e.y + e.ny * off[i]) * l.s + l.ty}, {tone, tone, tone, Byte(255 * a * level[i])}, {0, 0}});
    }
    const int points = static_cast<int>(edges_.size());
    for(int p = 0; p < points; ++p) for(int i = 0; i < 3; ++i) {
        const int a = 4 * p + i, b = 4 * ((p + 1) % points) + i;
        indices_.insert(indices_.end(), {a, a + 1, b, a + 1, b + 1, b});
    }
    Flush(nullptr);
}

void Canvas::Rect(s32 x, s32 y, s32 w, s32 h, Color c) { RoundRect(x, y, w, h, 0, c); }

void Canvas::RoundRect(s32 x, s32 y, s32 w, s32 h, s32 radius, Color c) {
    Fill(x, y, w, h, radius, 1, 1, nullptr, kNoUv, [&](float, float) { return c; });
}

void Canvas::Gradient(s32 x, s32 y, s32 w, s32 h, s32 radius, Color top, Color bottom) {
    const auto mix = [](Uint8 a, Uint8 b, float t) { return Byte(motion::Lerp(a, b, t)); };
    Fill(x, y, w, h, radius, 1, 1, nullptr, kNoUv, [&](float, float fy) { return Color(mix(top.r, bottom.r, fy), mix(top.g, bottom.g, fy), mix(top.b, bottom.b, fy), mix(top.a, bottom.a, fy)); });
}

void Canvas::FadeDown(s32 x, s32 y, s32 w, s32 h, Color c) {
    Fill(x, y, w, h, 0, 1, 1, nullptr, kNoUv, [&](float, float fy) { return Color(c.r, c.g, c.b, Byte(c.a * fy)); });
}

void Canvas::FadeRight(s32 x, s32 y, s32 w, s32 h, s32 radius, Color c) {
    Fill(x, y, w, h, radius, 12, 1, nullptr, kNoUv, [&](float fx, float) { return Color(c.r, c.g, c.b, Byte(c.a * (1 - motion::EaseInOut(fx)))); });
}

void Canvas::Bar(s32 x, s32 y, s32 w, s32 h, double ratio, bool alive) {
    RoundRect(x, y, w, h, h / 2, White(0.13f));
    const s32 fill = std::max(h, static_cast<s32>(w * std::clamp(ratio, 0.0, 1.0)));
    if(ratio <= 0) return;
    if(!alive) { RoundRect(x, y, fill, h, h / 2, theme::kText); return; }
    // A light runs along what is done.
    const float at = static_cast<float>(std::fmod(now_, 2.0) / 2.0) * 1.6f - 0.3f;
    Fill(x, y, fill, h, h / 2, 24, 1, nullptr, kNoUv, [&](float fx, float) {
        return Color(255, 255, 255, Byte(255 * (0.68f + 0.32f * std::max(0.0f, 1 - std::fabs(fx - at) / 0.22f))));
    });
}

void Canvas::Skeleton(s32 x, s32 y, s32 w, s32 h, s32 radius) {
    // The same light crosses every block, as if it were one surface.
    const float at = static_cast<float>(std::fmod(now_, 1.8) / 1.8) * 2600 - 340;
    Fill(x, y, w, h, radius, std::clamp(w / 40, 2, 32), 1, nullptr, kNoUv, [&](float fx, float fy) {
        const float d = std::fabs(static_cast<float>(x) + fx * static_cast<float>(w) + fy * 60 - at) / 300;
        return White(0.07f + 0.08f * std::max(0.0f, 1 - d));
    });
}

void Canvas::Focus(s32 x, s32 y, s32 w, s32 h, s32 radius, std::uint64_t moving) {
    const auto id = moving ? moving : (static_cast<std::uint64_t>(static_cast<std::uint16_t>(x)) << 48) | (static_cast<std::uint64_t>(static_cast<std::uint16_t>(y)) << 32) |
                    (static_cast<std::uint64_t>(static_cast<std::uint16_t>(w)) << 16) | static_cast<std::uint16_t>(h);
    // Never invisible: it lands at half strength and lights up.
    const Layer in(*this, 0.5f + 0.5f * Hot(id, true));
    const float head = static_cast<float>(std::fmod(now_, 5.0) / 5.0);
    Outline(x, y, w, h, radius, 4, 4, 14, [](float) { return 0.13f; });
    Outline(x, y, w, h, radius, 4, 7.5f, 0.75f, [&](float at) {
        float d = std::fabs(at - head);
        d = std::min(d, 1 - d);
        return 0.5f + 0.5f * motion::EaseInOut(std::max(0.0f, 1 - d / 0.24f));
    });
}

void Canvas::Halo(s32 x, s32 y, s32 w, s32 h, s32 radius) {
    const float breath = 0.55f + 0.45f * static_cast<float>(std::sin(now_ * 2.2));
    Outline(x, y, w, h, radius, 4, 8, 0.75f, [](float) { return 0.95f; });
    Outline(x, y, w, h, radius, 8, 9, 18, [&](float) { return 0.12f + 0.2f * breath; });
}

void Canvas::Glare(s32 x, s32 y, s32 w, s32 h, s32 radius, double age) {
    const double t = (age - 0.12) / 0.75;
    if(t <= 0 || t >= 1) return;
    const float at = -0.4f + 2.4f * motion::EaseInOut(static_cast<float>(t));
    Fill(x, y, w, h, radius, 18, 8, nullptr, kNoUv, [&](float fx, float fy) {
        return White(0.26f * std::max(0.0f, 1 - std::fabs(fx + fy * 0.6f - at) / 0.3f));
    });
}

void Canvas::Shadow(s32 x, s32 y, s32 w, s32 h, s32 radius, s32 spread, float strength) {
    if(strength <= 0) return;
    // It falls a little, so it starts under the box.
    const float drop = static_cast<float>(spread) / 3, soft = static_cast<float>(spread);
    for(const float reach : {soft, soft / 2, soft / 4})
        Outline(x, y + drop, w, h, radius, -drop - 2, 0, reach, [&](float) { return strength / 3; }, 0);
}

// ---- Glass ----------------------------------------------------------------------

void Canvas::Capture() {
    if(!scene_ || !blur_[0] || !blur_[1] || !blur_[2]) return;
    auto copy = [](SDL_Texture *from, SDL_Texture *to) {
        SDL_SetRenderTarget(R(), to);
        SDL_SetTextureBlendMode(from, SDL_BLENDMODE_NONE);
        SDL_SetTextureAlphaMod(from, 255);
        SDL_RenderCopy(R(), from, nullptr, nullptr);
    };
    copy(scene_, blur_[0]);
    copy(blur_[0], blur_[1]);
    int at = 1;
    // Average of the picture and four shifted copies, wider on each pass.
    for(const float d : {1.5f, 2.5f, 3.5f, 4.5f}) {
        SDL_Texture *from = blur_[at], *to = blur_[3 - at];
        copy(from, to);
        SDL_SetTextureBlendMode(from, SDL_BLENDMODE_BLEND);
        int n = 2;
        for(const auto &[sx, sy] : {std::pair{-d, -d}, {d, -d}, {-d, d}, {d, d}}) {
            SDL_SetTextureAlphaMod(from, static_cast<Uint8>(255 / n++));
            const SDL_FRect dst{sx, sy, 240, 135};
            SDL_RenderCopyF(R(), from, nullptr, &dst);
        }
        SDL_SetTextureAlphaMod(from, 255);
        at = 3 - at;
    }
    glass_ = blur_[at];
    SDL_SetTextureBlendMode(glass_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(R(), scene_);
    ApplyClip();  // changing the target forgets it
}

SDL_FRect Canvas::OnScreen(s32 x, s32 y, s32 w, s32 h) const {
    const Transform &l = layers_.back();
    return {(static_cast<float>(x) * l.s + l.tx) / theme::kScreenW, (static_cast<float>(y) * l.s + l.ty) / theme::kScreenH,
            static_cast<float>(w) * l.s / theme::kScreenW, static_cast<float>(h) * l.s / theme::kScreenH};
}

void Canvas::Glass(s32 x, s32 y, s32 w, s32 h, s32 radius, float light) {
    if(glass_) Fill(x, y, w, h, radius, 1, 1, glass_, OnScreen(x, y, w, h), [](float, float) { return Color(205, 205, 210, 255); });
    Fill(x, y, w, h, radius, 1, 1, nullptr, kNoUv, [&](float, float fy) { return White(0.12f - 0.05f * fy + 0.08f * light); });
    // The top edge catches the light.
    Outline(x, y, w, h, radius, -1.75f, -0.75f, 0.75f, [&](float at) {
        const float up = 0.5f + 0.5f * std::cos((at - 0.875f) * 2 * static_cast<float>(M_PI));
        return 0.07f + (0.2f + 0.15f * light) * up;
    });
}

void Canvas::Veil(float t) {
    Capture();
    const s32 w = theme::kScreenW, h = theme::kScreenH;
    if(glass_) Fill(0, 0, w, h, 0, 1, 1, glass_, {0, 0, 1, 1}, [&](float, float) { return White(t); });
    Rect(0, 0, w, h, {0, 0, 0, Byte(120 * t)});
    Capture();
}

// ---- Pictures ---------------------------------------------------------------------

SDL_FRect Canvas::Crop(SDL_Texture *tex, s32 w, s32 h) const {
    s32 tw = 0, th = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
    if(tw <= 0 || th <= 0) return {0, 0, 1, 1};
    const float box = static_cast<float>(w) / static_cast<float>(h), pic = static_cast<float>(tw) / static_cast<float>(th);
    if(pic > box) return {(1 - box / pic) / 2, 0, box / pic, 1};
    return {0, (1 - pic / box) / 2, 1, pic / box};
}

void Canvas::Image(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, float alpha) {
    if(tex) Fill(x, y, w, h, radius, 1, 1, tex, Crop(tex, w, h), [&](float, float) { return White(alpha); });
}

void Canvas::ImageFadeLeft(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, float fade, float alpha) {
    if(tex) Fill(x, y, w, h, radius, 20, 1, tex, Crop(tex, w, h), [&](float fx, float) { return White(alpha * motion::EaseInOut(std::min(1.0f, fx / fade))); });
}

void Canvas::Ambient(SDL_Texture *tex, float alpha) {
    if(!tex) return;
    // Drifts slowly, so the glass over it is never still.
    const float dx = 0.06f * static_cast<float>(std::sin(now_ / 7)), dy = 0.05f * static_cast<float>(std::cos(now_ / 9));
    Fill(0, 0, theme::kScreenW, theme::kScreenH, 0, 4, 8, tex, {0.08f + dx, 0.2f + dy, 0.84f, 0.55f}, [&](float, float fy) {
        return Color(150, 150, 150, Byte(255 * alpha * (1 - fy) * (1 - 0.35f * fy)));
    });
}

void Canvas::DrawIcon(Icon icon, s32 x, s32 y, s32 size, Color c) {
    if(!icons_loaded_) {
        icons_loaded_ = true;
        icons_ = pu::ui::render::LoadImageFromFile("romfs:/ui_icons.png");
        if(icons_) {
            SDL_SetTextureBlendMode(icons_, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(icons_, SDL_ScaleModeLinear);
        }
    }
    if(!icons_) return;
    SDL_SetTextureColorMod(icons_, c.r, c.g, c.b);
    const SDL_Rect src{static_cast<s32>(icon) * kIconTile + 4, 4, kIconTile - 8, kIconTile - 8};
    const Transform &l = layers_.back();
    SDL_SetTextureAlphaMod(icons_, Byte(c.a * l.a));
    const SDL_FRect dst{static_cast<float>(x) * l.s + l.tx, static_cast<float>(y) * l.s + l.ty, static_cast<float>(size) * l.s, static_cast<float>(size) * l.s};
    SDL_RenderCopyF(R(), icons_, &src, &dst);
}

const Canvas::TextTex &Canvas::Rendered(const std::string &s, s32 size) {
    auto &t = texts_[Key(s, size)];
    t.used = frame_;
    if(!t.tex) {
        if(SDL_Surface *surface = font_.Render(s, size)) {
            t.w = surface->w - 2;
            t.h = surface->h;
            t.tex = SDL_CreateTextureFromSurface(R(), surface);
            SDL_FreeSurface(surface);
            if(t.tex) {
                SDL_SetTextureBlendMode(t.tex, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(t.tex, SDL_ScaleModeLinear);
            }
        }
    }
    return t;
}

s32 Canvas::LineHeight(s32 size) {
    switch(size) {
        case theme::kSmall: return 37;
        case theme::kBody:  return 41;
        case theme::kHead:  return 50;
        case theme::kTitle: return 61;
        default:            return size * 136 / 100;
    }
}

s32 Canvas::Width(const std::string &s, s32 size) {
    return s.empty() ? 0 : Rendered(s, size).w;
}

s32 Canvas::Text(s32 x, s32 y, const std::string &s, s32 size, Color c) {
    if(s.empty()) return 0;
    const TextTex &t = Rendered(s, size);
    if(!t.tex) return 0;
    SDL_SetTextureColorMod(t.tex, c.r, c.g, c.b);
    // Capitals are centered in the reserved line, so all texts share baselines.
    const s32 baseline = y + (LineHeight(size) + font_.CapHeight(size)) / 2;
    const Transform &l = layers_.back();
    SDL_SetTextureAlphaMod(t.tex, Byte(c.a * l.a));
    const SDL_FRect dst{static_cast<float>(x) * l.s + l.tx, static_cast<float>(baseline - TextEngine::Ascent(size)) * l.s + l.ty,
                        static_cast<float>(t.w + 2) * l.s, static_cast<float>(t.h) * l.s};
    SDL_RenderCopyF(R(), t.tex, nullptr, &dst);
    return t.w;
}

s32 Canvas::TextRight(s32 right, s32 y, const std::string &s, s32 size, Color c) {
    return Text(right - Width(s, size), y, s, size, c);
}

s32 Canvas::TextCenter(s32 x, s32 y, s32 w, s32 h, const std::string &s, s32 size, Color c) {
    const std::string &fit = Fit(s, size, w);
    return Text(x + (w - Width(fit, size)) / 2, y + (h - LineHeight(size)) / 2, fit, size, c);
}

const std::string &Canvas::Fit(const std::string &s, s32 size, s32 w) {
    auto [it, fresh] = fits_.try_emplace(Key(s, size, w));
    it->second.used = frame_;
    if(fresh) {
        std::string line = s;
        std::replace(line.begin(), line.end(), '\n', ' ');
        if(font_.Measure(line, size) > w) {
            line.erase(FitPrefix(font_, line, size, w, "..."));
            while(!line.empty() && (line.back() == ' ' || line.back() == '.')) line.pop_back();
            line += "...";
        }
        it->second.text = std::move(line);
    }
    return it->second.text;
}

s32 Canvas::TextFit(s32 x, s32 y, s32 w, const std::string &s, s32 size, Color c) {
    return Text(x, y, Fit(s, size, w), size, c);
}

s32 Canvas::TextSlide(s32 x, s32 y, s32 w, const std::string &s, s32 size, Color c) {
    const s32 full = Width(s, size);
    if(full <= 0) return TextFit(x, y, w, s, size, c);  // longer than a texture can be
    if(full <= w) return Text(x, y, s, size, c);
    if(slide_text_ != s || frame_ - slide_seen_ > 2) {
        slide_text_  = s;
        slide_start_ = frame_;
    }
    slide_seen_ = frame_;
    constexpr s32 kPause = 50;
    const s32 over = full - w, travel = over / 2 + 1;
    const s32 t = static_cast<s32>((frame_ - slide_start_) % static_cast<std::uint32_t>(travel + 2 * kPause));
    const s32 off = std::clamp((t - kPause) * 2, 0, over);
    Clip(x, y - 4, w, LineHeight(size) + 8);
    Text(x - off, y, s, size, c);
    Unclip();
    return w;
}

const Canvas::Wrapped &Canvas::Wrap(const std::string &s, s32 size, s32 w, std::size_t max_lines) {
    auto [it, fresh] = wraps_.try_emplace(Key(s, size, w, max_lines));
    it->second.used = frame_;
    Wrapped &out = it->second.value;
    if(!fresh) return out;

    auto fits = [&](const std::string &t) { return font_.Measure(t, size) <= w; };
    std::istringstream paragraphs(s);
    std::string para;
    // Stop as soon as the limit is passed: descriptions can be very long.
    while(out.lines.size() <= max_lines && std::getline(paragraphs, para)) {
        std::istringstream words(para);
        std::string word, line;
        while(out.lines.size() <= max_lines && words >> word) {
            const std::string candidate = line.empty() ? word : line + " " + word;
            if(fits(candidate)) { line = candidate; continue; }
            if(!line.empty()) { out.lines.push_back(line); line.clear(); }
            while(!fits(word)) {
                std::size_t cut = FitPrefix(font_, word, size, w, "");
                if(cut == 0) cut = Utf8Next(word, 0);
                if(cut >= word.size()) break;
                out.lines.push_back(word.substr(0, cut));
                word.erase(0, cut);
            }
            line = word;
        }
        out.lines.push_back(line);
    }
    while(!out.lines.empty() && out.lines.back().empty()) out.lines.pop_back();
    if(out.lines.size() > max_lines) {
        out.cut = true;
        out.lines.resize(max_lines);
        std::string &last = out.lines.back();
        last.erase(FitPrefix(font_, last, size, w, "..."));
        while(!last.empty() && (last.back() == ' ' || last.back() == '.')) last.pop_back();
        last += "...";
    }
    return out;
}

s32 Canvas::TextWrap(s32 x, s32 y, s32 w, std::size_t max_lines, const std::string &s, s32 size, Color c) {
    const std::vector<std::string> lines = Wrap(s, size, w, max_lines).lines;
    for(const auto &l : lines) {
        Text(x, y, l, size, c);
        y += LineHeight(size);
    }
    return static_cast<s32>(lines.size());
}

}
