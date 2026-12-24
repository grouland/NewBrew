#include <ui/DiscoverTab.hpp>

#include <algorithm>
#include <map>

#include <app/Format.hpp>
#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;
using State = CatalogStore::State;

namespace {

bool ByDate(const EntryRef &a, const EntryRef &b) {
    return a->release_date != b->release_date ? a->release_date > b->release_date : a->key < b->key;
}

// Names with at least |min| items, the most frequent first.
std::vector<std::string> Frequent(const std::map<std::string, std::size_t> &counts, std::size_t min, std::size_t max) {
    std::vector<std::pair<std::string, std::size_t>> v;
    for(const auto &kv : counts) if(!kv.first.empty() && kv.second >= min) v.push_back(kv);
    std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    std::vector<std::string> out;
    for(std::size_t i = 0; i < std::min(max, v.size()); ++i) out.push_back(v[i].first);
    return out;
}

}

void DiscoverTab::Tick() {
    const std::uint32_t g = sv_.catalog->Revision(Source::Games), p = sv_.catalog->Revision(Source::Ports);
    if(g != revisions_[0] || p != revisions_[1]) {
        revisions_[0] = g;
        revisions_[1] = p;
        Rebuild();
    }

    const double now = motion::Now(), dt = last_tick_ < 0 ? 0 : std::min(now - last_tick_, 0.1);
    last_tick_ = now;
    if(highlights_.empty()) return;
    if(stay_top_ && area_ == Area::Button && (slide_ += dt) >= kSlideTime) {
        slide_ = 0;
        shown_ = (shown_ + 1) % static_cast<s32>(highlights_.size());
    }
    if(area_ == Area::List) slide_ = 0;
    if(art_ != highlights_[shown_]) {
        old_art_   = art_;
        art_       = highlights_[shown_];
        art_start_ = now;
    }
}

s32 DiscoverTab::Showing() const {
    const auto &d = sv_.config->discover;
    return d == "games" ? 1 : d == "ports" ? 2 : 0;
}

void DiscoverTab::Show(s32 i) {
    if(i == Showing()) return;
    sv_.config->discover = i == 1 ? "games" : i == 2 ? "ports" : "";
    if(!sv_.config->Save()) sv_.shell->Toast(tr("settings.save_failed"));
    highlights_.clear();
    rails_.clear();
    shown_ = 0;
    slide_ = 0;
    ToTop();
    Rebuild();
}

EntryRef DiscoverTab::Ambient() const {
    if(highlights_.empty()) return nullptr;
    if(area_ == Area::Rails && rail_ < static_cast<s32>(rails_.size()) && !rails_[rail_].items.empty()) return rails_[rail_].items[rails_[rail_].sel];
    return highlights_[shown_];
}

void DiscoverTab::Rebuild() {
    const EntryRef shown = shown_ < static_cast<s32>(highlights_.size()) ? highlights_[shown_] : nullptr;
    const std::vector<Rail> old = std::move(rails_);
    highlights_.clear();
    rails_.clear();

    // Highlights: newest first, complete entries first, alternating the tabs.
    std::vector<EntryRef> pool[2], all;
    for(const Source s : {Source::Games, Source::Ports}) {
        if(!Shows(s)) continue;
        auto &v = pool[static_cast<int>(s)];
        v = sv_.catalog->AllFiles(s);
        all.insert(all.end(), v.begin(), v.end());
        std::stable_sort(v.begin(), v.end(), [](const EntryRef &a, const EntryRef &b) {
            const bool x = !a->icon_url.empty() && !a->description.empty(), y = !b->icon_url.empty() && !b->description.empty();
            return x != y ? x : a->release_date > b->release_date;
        });
    }
    for(std::size_t i = 0; highlights_.size() < kHighlights && (i < pool[0].size() || i < pool[1].size()); ++i)
        for(const auto &v : pool)
            if(i < v.size() && highlights_.size() < kHighlights) highlights_.push_back(v[i]);

    auto add = [&](std::string title, std::vector<EntryRef> items) {
        if(items.size() < kMinItems || rails_.size() >= kMaxRails) return;
        std::stable_sort(items.begin(), items.end(), ByDate);
        Rail r;
        r.total = static_cast<s32>(items.size());
        if(items.size() > kRailItems) items.resize(kRailItems);
        r.title = std::move(title);
        r.items = std::move(items);
        rails_.push_back(std::move(r));
    };
    auto pick = [&](auto keep) {
        std::vector<EntryRef> v;
        std::copy_if(all.begin(), all.end(), std::back_inserter(v), keep);
        return v;
    };

    add(tr("discover.recent"), pick([](const EntryRef &e) { return e->release_date != 0; }));
    std::map<std::string, std::size_t> origins, genres;
    for(const auto &e : all) {
        if(e->source == Source::Ports) ++origins[e->ported_from];
        for(const auto &g : e->genres) ++genres[g];
    }
    for(const auto &o : Frequent(origins, kMinItems, 2))
        add(trf("discover.from", {o}), pick([&](const EntryRef &e) { return e->source == Source::Ports && e->ported_from == o; }));
    for(const auto &g : Frequent(genres, kMinItems, 3))
        add(g, pick([&](const EntryRef &e) { return std::find(e->genres.begin(), e->genres.end(), g) != e->genres.end(); }));
    if(rails_.empty() && !all.empty()) {
        std::stable_sort(all.begin(), all.end(), [](const EntryRef &a, const EntryRef &b) { return a->key < b->key; });
        Rail r;
        r.title = tr("discover.catalog");
        r.items = all;
        r.total = static_cast<s32>(all.size());
        if(r.items.size() > kRailItems) r.items.resize(kRailItems);
        rails_.push_back(std::move(r));
    }

    // Keep positions when the second catalog arrives or the language changes.
    for(std::size_t i = 0; i < std::min(old.size(), rails_.size()); ++i) {
        if(old[i].items.empty() || old[i].sel == 0) continue;
        const Entry &item = *old[i].items[old[i].sel];
        for(std::size_t j = 0; j < rails_[i].items.size(); ++j)
            if(SameItem(*rails_[i].items[j], item)) { rails_[i].Move(static_cast<s32>(j)); break; }
    }
    shown_ = 0;
    for(std::size_t i = 0; i < highlights_.size(); ++i) if(shown && SameItem(*highlights_[i], *shown)) shown_ = static_cast<s32>(i);
    if(rail_ >= static_cast<s32>(rails_.size())) ToTop();
}

bool DiscoverTab::Loading() const {
    const auto loading = [this](Source s) { return Shows(s) && sv_.catalog->Current(s).state == State::Loading; };
    return highlights_.empty() && (loading(Source::Games) || loading(Source::Ports));
}

void DiscoverTab::MessageAction() {
    // One that is not shown counts as not there.
    const bool g = !Shows(Source::Games) || sv_.catalog->Current(Source::Games).state == State::NoSource;
    const bool p = !Shows(Source::Ports) || sv_.catalog->Current(Source::Ports).state == State::NoSource;
    if(g && p) { sv_.shell->GoTo(Tab::Settings); return; }
    if(!g) sv_.catalog->Retry(Source::Games);
    if(!p) sv_.catalog->Retry(Source::Ports);
}

void DiscoverTab::OnButton(u64 k) {
    if(k & key::X) { Show((Showing() + 1) % 3); return; }
    if(Loading()) return;
    if(highlights_.empty()) { if(k & key::A) MessageAction(); return; }
    if(k & key::B) { ToTop(); return; }

    const s32 n = static_cast<s32>(highlights_.size());
    switch(area_) {
        case Area::Button:
            if(k & key::A) sv_.shell->OpenDetails(highlights_[shown_]);
            else if(k & key::Right) area_ = Area::List;
            else if((k & key::Down) && !rails_.empty()) { area_ = Area::Rails; rail_ = 0; }
            break;
        case Area::List:
            if(k & key::A) sv_.shell->OpenDetails(highlights_[shown_]);
            else if(k & key::Left) area_ = Area::Button;
            else if((k & key::Up) && shown_ > 0) --shown_;
            else if(k & key::Down) {
                if(shown_ < n - 1) ++shown_;
                else if(!rails_.empty()) { area_ = Area::Rails; rail_ = 0; }
            }
            break;
        case Area::Rails: {
            Rail &r = rails_[rail_];
            if(k & key::A) sv_.shell->OpenDetails(r.items[r.sel]);
            else if(k & key::Left) r.Move(-1);
            else if(k & key::Right) r.Move(1);
            else if((k & key::Down) && rail_ < static_cast<s32>(rails_.size()) - 1) { ++rail_; stay_top_ = false; }
            else if(k & key::Up) {
                if(rail_ == 0) ToTop();
                else if(--rail_ == 0) stay_top_ = true;
            }
            break;
        }
    }
}

void DiscoverTab::OnTap(s32 x, s32 y) {
    if(stay_top_) for(s32 i = 0; i < 3; ++i) if(kShow[i].Has(x, y)) { Show(i); return; }
    if(Loading()) return;
    if(highlights_.empty()) { if(kMessageButton.Has(x, y)) MessageAction(); return; }
    if(stay_top_) {
        if(kPanel.Has(x, y)) { area_ = Area::Button; sv_.shell->OpenDetails(highlights_[shown_]); return; }
        for(s32 i = 0; i < static_cast<s32>(highlights_.size()); ++i) {
            if(!ListBox(i).Has(x, y)) continue;
            area_  = Area::List;
            shown_ = i;
            sv_.shell->OpenDetails(highlights_[i]);
            return;
        }
        if(rails_.empty()) return;
        if(const EntryRef e = rails_[0].Hit(kTopRailY, x, y)) { area_ = Area::Rails; rail_ = 0; sv_.shell->OpenDetails(e); }
        return;
    }
    const s32 first = FirstRail();
    for(s32 i = 0; i < 3 && first + i < static_cast<s32>(rails_.size()); ++i) {
        if(y >= kFooterY) return;
        if(const EntryRef e = rails_[first + i].Hit(RailY(i), x, y)) {
            if(i < 2) rail_ = std::max(1, first + i);
            sv_.shell->OpenDetails(e);
            return;
        }
    }
}

void DiscoverTab::OnDrag(s32 dx, s32 dy) {
    if(rails_.empty()) return;
    if(dy != 0) {
        const s32 to = std::clamp((stay_top_ ? 0 : rail_) + dy, 0, static_cast<s32>(rails_.size()) - 1);
        if(to == 0) { ToTop(); return; }
        rail_     = to;
        area_     = Area::Rails;
        stay_top_ = false;
    } else if(area_ == Area::Rails || stay_top_) {
        rails_[stay_top_ ? 0 : rail_].Scroll(dx);
    }
}

Hints DiscoverTab::GetHints() const {
    Hints h;
    if(!Loading()) h.push_back({glyph::A, highlights_.empty() ? tr("hints.select_ok") : tr("hints.open")});
    h.push_back({glyph::X, tr("discover.show")});
    if(Loading()) return h;
    if(area_ != Area::Button) h.push_back({glyph::B, tr("hints.top")});
    return h;
}

void DiscoverTab::DrawShow(Canvas &c) {
    static constexpr const char *kNames[] = {"discover.all", "nav.games", "nav.ports"};
    auto back = kBg;  // a light cover would hide the ones not chosen
    back.a = 160;
    c.RoundRect(kShow[0].x - 8, kShow[0].y - 8, kShow[2].x + kShow[2].w - kShow[0].x + 16, kShow[0].h + 16, kShow[0].h / 2 + 8, back);
    for(s32 i = 0; i < 3; ++i) DrawPill(c, kShow[i], tr(kNames[i]), i == Showing() ? PillStyle::On : PillStyle::Off);
}

// The covers are square: the blurred one fills the panel and the sharp one comes
// out of it on the right.
void DiscoverTab::DrawArt(Canvas &c, const Entry &e, float alpha) {
    if(alpha <= 0) return;
    const float ready = sv_.covers->Fade(e.icon_url, CoverStore::Size::Blur);
    if(SDL_Texture *blur = BlurOf(*sv_.covers, e.icon_url)) c.Image(blur, kPanel.x, kPanel.y, kPanel.w, kPanel.h, 20, alpha * ready);
    SDL_Texture *tex = sv_.covers->Get(e.icon_url, CoverStore::Size::Large);
    float fade = sv_.covers->Fade(e.icon_url, CoverStore::Size::Large);
    if(!tex) { tex = sv_.covers->Get(e.icon_url, CoverStore::Size::Thumb); fade = sv_.covers->Fade(e.icon_url, CoverStore::Size::Thumb); }
    c.ImageFadeLeft(tex, kPanel.x + kPanel.w - 640, kPanel.y, 640, kPanel.h, 20, 0.42f, alpha * fade);
}

void DiscoverTab::DrawTop(Canvas &c) {
    using namespace motion;
    const EntryRef &e = highlights_[shown_];
    c.Glass(kPanel.x, kPanel.y, kPanel.w, kPanel.h, 20);
    const float t = EaseInOut(Progress(art_start_, 0.6));
    if(old_art_ && t < 1) DrawArt(c, *old_art_, 1);
    if(art_) DrawArt(c, *art_, old_art_ ? t : 1);
    c.FadeRight(kPanel.x, kPanel.y, 1060, kPanel.h, 20, {0, 0, 0, 225});
    c.Capture();

    {
        const std::string kind = JoinDot({KindName(e->source), e->genre});
        const Canvas::Layer rise = Rise(c, art_start_, 0, 18);
        const std::string &fit = c.Fit(kind, kSmall, 720);
        const s32 w = c.Width(fit, kSmall) + 40;
        c.Glass(96, 164, w, 46, 23, 0.4f);
        c.TextCenter(96, 164, w, 46, fit, kSmall, kText);
    }
    s32 y = 222;
    { const Canvas::Layer rise = Rise(c, art_start_, 1, 18); y += 58 * c.TextWrap(96, y, 760, 2, e->name, kTitle, kText) + 12; }
    {
        const Canvas::Layer rise = Rise(c, art_start_, 2, 18);
        c.TextFit(96, y, 760, JoinDot({e->release_date ? std::to_string(e->release_date / 10000) : "",
            e->size ? pinx::app::HumanSize(e->size) : "", e->publisher}), kSmall, kText2);
    }
    { const Canvas::Layer rise = Rise(c, art_start_, 3, 18); c.TextWrap(96, y + 46, 720, 3, e->description, kSmall, kText); }
    DrawButton(c, kButton, tr("discover.view"), ButtonStyle::Primary, area_ == Area::Button);
    DrawShow(c);

    for(s32 i = 0; i < static_cast<s32>(highlights_.size()); ++i) {
        const Entry &item = *highlights_[i];
        const Box b = ListBox(i);
        const bool on = area_ == Area::List && i == shown_;
        if(i == shown_) DrawTile(c, b, 18, on);
        DrawCover(c, *sv_.covers, item, {1468, b.y + 12, 72, 72}, 10);
        const s32 lines = static_cast<s32>(c.Wrap(item.name, kSmall, 300, 2).lines.size());
        c.TextWrap(1556, b.y + (92 - 37 * lines) / 2, 300, 2, item.name, kSmall, i == shown_ ? kText : kText2);
        if(i == shown_ && area_ != Area::List) c.Bar(1476, b.y + 89, 376, 3, slide_ / kSlideTime);
    }
}

void DiscoverTab::Draw(Canvas &c) {
    if(Loading()) {
        c.Skeleton(kPanel.x, kPanel.y, kPanel.w, kPanel.h, 20);
        c.Text(96, 168, tr("browse.loading"), kSmall, kText2);
        DrawShow(c);
        for(s32 i = 0; i < 5; ++i) { const Box b = ListBox(i); c.Skeleton(b.x, b.y, b.w, b.h, 18); }
        for(s32 i = 0; i < 8; ++i)
            c.Skeleton(kMargin + i * Rail::kStep, kTopRailY + Rail::kCoverDy, Rail::kSize, Rail::kSize, 14);
        return;
    }
    if(highlights_.empty()) {
        const auto &g = sv_.catalog->Current(Source::Games), &p = sv_.catalog->Current(Source::Ports);
        DrawShow(c);
        const bool no_g = !Shows(Source::Games) || g.state == State::NoSource, no_p = !Shows(Source::Ports) || p.state == State::NoSource;
        if(no_g && no_p)
            DrawMessage(c, Showing() == 0 ? tr("state.nosource_any") : trf("state.nosource_title", {tr(Showing() == 1 ? "nav.games" : "nav.ports")}), tr("state.nosource_text"), tr("state.open_settings"));
        else if((!no_g && g.state == State::Error) || (!no_p && p.state == State::Error)) {
            const auto &l = !no_p && p.state == State::Error ? p : g;
            DrawMessage(c, tr("state.error_title"), ErrorText(l.error, l.error_text), tr("state.retry"));
        } else
            DrawMessage(c, tr("state.empty_title"), tr("discover.empty"), tr("state.retry"));
        return;
    }
    // Highlight and rows are one long page that slides.
    const s32 y0 = static_cast<s32>(scroll_.To(static_cast<float>(stay_top_ ? kTopRailY : RailY(0) - 372 * FirstRail()), 11));
    if(y0 > RailY(0) - 372) {
        const float gone = static_cast<float>(kTopRailY - y0) / 420;
        const Canvas::Layer away(c, 1 - gone, 0, static_cast<float>(y0 - kTopRailY));
        if(gone < 1) DrawTop(c);
    }
    for(s32 i = 0; i < static_cast<s32>(rails_.size()); ++i) {
        const s32 y = y0 + 372 * i;
        if(y > -300 && y < kFooterY) rails_[i].Draw(c, *sv_.covers, y, area_ == Area::Rails && i == rail_);
    }
    if(!stay_top_) c.FadeDown(0, kFooterY - 48, kScreenW, 48, kBg);
}

}
