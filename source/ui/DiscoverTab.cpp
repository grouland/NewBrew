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
    if(g == revisions_[0] && p == revisions_[1]) return;
    revisions_[0] = g;
    revisions_[1] = p;
    Rebuild();
}

void DiscoverTab::Rebuild() {
    const std::string shown = shown_ < static_cast<s32>(highlights_.size()) ? highlights_[shown_]->url : "";
    const std::vector<Rail> old = std::move(rails_);
    highlights_.clear();
    rails_.clear();

    // Highlights: newest first, complete entries first, alternating the tabs.
    std::vector<EntryRef> pool[2], all;
    for(const Source s : {Source::Games, Source::Ports}) {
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
        const std::string &url = old[i].items[old[i].sel]->url;
        for(std::size_t j = 0; j < rails_[i].items.size(); ++j)
            if(rails_[i].items[j]->url == url) { rails_[i].Move(static_cast<s32>(j)); break; }
    }
    shown_ = 0;
    for(std::size_t i = 0; i < highlights_.size(); ++i) if(highlights_[i]->url == shown) shown_ = static_cast<s32>(i);
    if(rail_ >= static_cast<s32>(rails_.size())) ToTop();
}

bool DiscoverTab::Loading() const {
    return highlights_.empty() && (sv_.catalog->Current(Source::Games).state == State::Loading ||
                                   sv_.catalog->Current(Source::Ports).state == State::Loading);
}

void DiscoverTab::MessageAction() {
    const bool g = sv_.catalog->Current(Source::Games).state == State::NoSource;
    const bool p = sv_.catalog->Current(Source::Ports).state == State::NoSource;
    if(g && p) { sv_.shell->GoTo(Tab::Settings); return; }
    if(!g) sv_.catalog->Retry(Source::Games);
    if(!p) sv_.catalog->Retry(Source::Ports);
}

void DiscoverTab::OnButton(u64 k) {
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
    if(Loading()) return h;
    h.push_back({glyph::A, highlights_.empty() ? tr("hints.select_ok") : tr("hints.open")});
    if(area_ != Area::Button) h.push_back({glyph::B, tr("hints.top")});
    return h;
}

void DiscoverTab::DrawTop(Canvas &c) {
    const EntryRef &e = highlights_[shown_];
    c.RoundRect(kPanel.x, kPanel.y, kPanel.w, kPanel.h, 16, kSurfaceLow);
    c.RoundRect(944, 152, 456, 456, 20, kSurface);
    DrawCover(c, *sv_.covers, *e, {960, 168, 424, 424}, 16, kSurface, CoverStore::Size::Large);

    c.TextFit(96, 168, 800, JoinDot({KindName(e->source), e->genre}), kSmall, kText2);
    c.TextWrap(96, 204, 800, 2, e->name, kTitle, kText);
    c.TextFit(96, 336, 800, JoinDot({e->release_date ? std::to_string(e->release_date / 10000) : "",
        e->size ? pinx::app::HumanSize(e->size) : "", e->publisher}), kSmall, kText2);
    c.TextWrap(96, 388, 800, 3, e->description, kSmall, kText);
    DrawButton(c, kButton, tr("discover.view"), ButtonStyle::Primary, area_ == Area::Button, kSurfaceLow);

    for(s32 i = 0; i < static_cast<s32>(highlights_.size()); ++i) {
        const Entry &item = *highlights_[i];
        const Box b = ListBox(i);
        if(area_ == Area::List && i == shown_) c.Focus(b.x, b.y, b.w, b.h, 12, kBg);
        c.RoundRect(b.x, b.y, b.w, b.h, 12, kSurface);
        if(i == shown_) c.Rect(b.x, b.y + 24, 4, 48, kText);
        DrawCover(c, *sv_.covers, item, {1468, b.y + 12, 72, 72}, 8, kSurface);
        const s32 lines = static_cast<s32>(c.Wrap(item.name, kSmall, 300, 2).lines.size());
        c.TextWrap(1556, b.y + (96 - 37 * lines) / 2, 300, 2, item.name, kSmall, i == shown_ ? kText : kText2);
    }
}

void DiscoverTab::Draw(Canvas &c) {
    if(Loading()) {
        c.RoundRect(kPanel.x, kPanel.y, kPanel.w, kPanel.h, 16, kSurface);
        c.Text(96, 168, tr("browse.loading"), kSmall, kText2);
        for(s32 i = 0; i < 5; ++i) { const Box b = ListBox(i); c.RoundRect(b.x, b.y, b.w, b.h, 12, kSurface); }
        for(s32 i = 0; i < 8; ++i)
            c.RoundRect(kMargin + i * Rail::kStep, kTopRailY + Rail::kCoverDy, Rail::kSize, Rail::kSize, 12, kSurface);
        return;
    }
    if(highlights_.empty()) {
        const auto &g = sv_.catalog->Current(Source::Games), &p = sv_.catalog->Current(Source::Ports);
        if(g.state == State::NoSource && p.state == State::NoSource)
            DrawMessage(c, tr("state.nosource_any"), tr("state.nosource_text"), tr("state.open_settings"));
        else if(g.state == State::Error || p.state == State::Error) {
            const auto &l = p.state == State::Error ? p : g;
            DrawMessage(c, tr("state.error_title"), l.error == CatalogStore::Error::Locked ? tr("state.locked_text")
                : tr(l.error == CatalogStore::Error::Invalid ? "browse.invalid_index" : "browse.fetch_failed") + l.error_text, tr("state.retry"));
        } else
            DrawMessage(c, tr("state.empty_title"), tr("discover.empty"), tr("state.retry"));
        return;
    }
    if(stay_top_) {
        DrawTop(c);
        if(!rails_.empty()) rails_[0].Draw(c, *sv_.covers, kTopRailY, area_ == Area::Rails);
        return;
    }
    const s32 first = FirstRail();
    for(s32 i = 0; i < 3 && first + i < static_cast<s32>(rails_.size()); ++i)
        rails_[first + i].Draw(c, *sv_.covers, RailY(i), area_ == Area::Rails && first + i == rail_);
}

}
