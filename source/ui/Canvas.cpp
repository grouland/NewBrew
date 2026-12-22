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
    draw_(*this);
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
    std::erase_if(wraps_, [this](const auto &kv) { return frame_ - kv.second.used > kKeepFrames; });
}

void Canvas::Release() {
    released_ = true;
    for(auto &[k, t] : texts_) if(t.tex) SDL_DestroyTexture(t.tex);
    for(auto &[k, t] : corners_) if(t) SDL_DestroyTexture(t);
    if(icons_) SDL_DestroyTexture(icons_);
    texts_.clear();
    corners_.clear();
    icons_ = nullptr;
    font_.Close();
}

void Canvas::Rect(s32 x, s32 y, s32 w, s32 h, Color c) {
    if(w <= 0 || h <= 0) return;
    const SDL_Rect r{x, y, w, h};
    SDL_SetRenderDrawBlendMode(R(), SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(R(), c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(R(), &r);
}

SDL_Texture *Canvas::Corner(s32 radius, bool inverse) {
    const s32 key = inverse ? -radius : radius;
    if(const auto it = corners_.find(key); it != corners_.end()) return it->second;

    SDL_Texture *tex = nullptr;
    if(SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, radius, radius, 32, SDL_PIXELFORMAT_RGBA32)) {
        for(s32 y = 0; y < radius; ++y) {
            auto *row = static_cast<Uint8 *>(s->pixels) + y * s->pitch;
            for(s32 x = 0; x < radius; ++x) {
                const double dx = radius - (x + 0.5), dy = radius - (y + 0.5);
                double a = std::clamp(radius - std::sqrt(dx * dx + dy * dy) + 0.5, 0.0, 1.0);
                if(inverse) a = 1.0 - a;
                row[x * 4] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                row[x * 4 + 3] = static_cast<Uint8>(std::lround(a * 255));
            }
        }
        tex = SDL_CreateTextureFromSurface(R(), s);
        SDL_FreeSurface(s);
        if(tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    corners_[key] = tex;
    return tex;
}

void Canvas::Corners(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, Color c) {
    if(!tex) return;
    SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(tex, c.a);
    const struct { s32 x, y; int flip; } at[] = {
        {x, y, SDL_FLIP_NONE},
        {x + w - radius, y, SDL_FLIP_HORIZONTAL},
        {x, y + h - radius, SDL_FLIP_VERTICAL},
        {x + w - radius, y + h - radius, SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL},
    };
    for(const auto &p : at) {
        const SDL_Rect dst{p.x, p.y, radius, radius};
        SDL_RenderCopyEx(R(), tex, nullptr, &dst, 0, nullptr, static_cast<SDL_RendererFlip>(p.flip));
    }
}

void Canvas::RoundRect(s32 x, s32 y, s32 w, s32 h, s32 radius, Color c) {
    if(w <= 0 || h <= 0) return;
    radius = std::min({radius, w / 2, h / 2});
    if(radius <= 0) { Rect(x, y, w, h, c); return; }
    Rect(x + radius, y, w - 2 * radius, radius, c);
    Rect(x, y + radius, w, h - 2 * radius, c);
    Rect(x + radius, y + h - radius, w - 2 * radius, radius, c);
    Corners(Corner(radius, false), x, y, w, h, radius, c);
}

void Canvas::Focus(s32 x, s32 y, s32 w, s32 h, s32 radius, Color gap) {
    RoundRect(x - 8, y - 8, w + 16, h + 16, radius + 8, theme::kText);
    RoundRect(x - 4, y - 4, w + 8, h + 8, radius + 4, gap);
}

void Canvas::Bar(s32 x, s32 y, s32 w, s32 h, double ratio) {
    RoundRect(x, y, w, h, h / 2, theme::kTrack);
    const s32 fill = static_cast<s32>(w * std::clamp(ratio, 0.0, 1.0));
    if(fill > 0) RoundRect(x, y, std::max(fill, h), h, h / 2, theme::kText);
}

void Canvas::Image(SDL_Texture *tex, s32 x, s32 y, s32 w, s32 h, s32 radius, Color around) {
    if(!tex) return;
    s32 tw = 0, th = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
    if(tw <= 0 || th <= 0) return;
    SDL_Rect src{0, 0, tw, th};
    if(static_cast<s64>(tw) * h > static_cast<s64>(th) * w) {
        src.w = th * w / h;
        src.x = (tw - src.w) / 2;
    } else {
        src.h = tw * h / w;
        src.y = (th - src.h) / 2;
    }
    const SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(R(), tex, &src, &dst);
    if(radius > 0) Corners(Corner(radius, true), x, y, w, h, radius, around);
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
    const SDL_Rect dst{x, y, size, size};
    SDL_RenderCopy(R(), icons_, &src, &dst);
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
            if(t.tex) SDL_SetTextureBlendMode(t.tex, SDL_BLENDMODE_BLEND);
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
    const SDL_Rect dst{x, baseline - TextEngine::Ascent(size), t.w + 2, t.h};
    SDL_RenderCopy(R(), t.tex, nullptr, &dst);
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

void Canvas::Clip(s32 x, s32 y, s32 w, s32 h) {
    const SDL_Rect r{x, y, w, h};
    SDL_RenderSetClipRect(R(), &r);
}

void Canvas::Unclip() {
    SDL_RenderSetClipRect(R(), nullptr);
}

}
