#include <ui/DiscoverTab.hpp>

#include <algorithm>
#include <map>
#include <unordered_map>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <catalog/GameMetadata.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;
using State = CatalogStore::State;

namespace {

using List = std::vector<const EntryRef *>;

// The genres everybody looks for, as LocalGenres() knows them, in the order of the rows.
constexpr const char *kMainGenres[] = {"Action", "Adventure", "Role-Playing", "Racing", "Puzzle", "Platformer", "Fighting", "Sports", "Shooter", "Strategy", "Simulation", "Party"};

// The first |n| of |list|, in order: the rest is not sorted, because a store has thousands of items.
template <class Before>
std::vector<EntryRef> First(List list, std::size_t n, Before before) {
    n = std::min(n, list.size());
    std::partial_sort(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(n), list.end(), [&](const EntryRef *a, const EntryRef *b) { return before(**a, **b); });
    std::vector<EntryRef> out;
    for(std::size_t i = 0; i < n; ++i) out.push_back(*list[i]);
    return out;
}

// Names with at least |min| items, the most frequent first.
std::vector<std::string> Frequent(const std::map<std::string, List> &lists, std::size_t min, std::size_t max) {
    std::vector<std::pair<std::string, std::size_t>> v;
    for(const auto &[name, list] : lists) if(!name.empty() && list.size() >= min) v.emplace_back(name, list.size());
    std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    std::vector<std::string> out;
    for(std::size_t i = 0; i < std::min(max, v.size()); ++i) out.push_back(v[i].first);
    return out;
}

}

Showcase::Showcase(std::array<std::vector<EntryRef>, kSourceCount> pool, SortBy order) {
    // Highlights: the best rated of each tab, alternating the tabs. Only without enough of them,
    // the others: complete entries first, then the newest.
    std::array<std::vector<EntryRef>, kSourceCount> best;
    List all, rated, dated, sized;
    for(std::size_t s = 0; s < pool.size(); ++s) {
        List list;
        for(const auto &e : pool[s]) list.push_back(&e);
        best[s] = First(list, kHighlights, [](const Entry &a, const Entry &b) {
            const bool x = !a.icon_url.empty() && !a.description.empty(), y = !b.icon_url.empty() && !b.description.empty();
            return a.score != b.score ? a.score > b.score : x != y ? x : a.release_date != b.release_date ? a.release_date > b.release_date : a.key < b.key;
        });
        all.insert(all.end(), list.begin(), list.end());
    }
    for(const bool with : {true, false})
        for(std::size_t i = 0; i < kHighlights; ++i)
            for(const auto &v : best)
                if(i < v.size() && (v[i]->score > 0) == with && highlights.size() < kHighlights) highlights.push_back(v[i]);

    // The same genre has another name in each language and store.
    const auto language = pinx::catalog::MetadataLanguage();
    const std::string first_person = pinx::catalog::LocalGenres("First-Person Shooter", language);
    const auto name_of = [&](std::string_view genre) {
        std::string name = pinx::catalog::LocalGenres(genre, language);
        return name == first_person ? pinx::catalog::LocalGenres("Shooter", language) : name;
    };
    std::map<std::string, List> origins, genres;
    std::unordered_map<std::string, List *> genre_of;
    for(const EntryRef *e : all) {
        const Entry &item = **e;
        if(item.score != 0) rated.push_back(e);
        if(item.release_date != 0) dated.push_back(e);
        if(item.size != 0) sized.push_back(e);
        if(item.source == Source::Ports) origins[item.ported_from].push_back(e);
        for(const auto &g : item.genres) {
            const auto [it, added] = genre_of.try_emplace(g, nullptr);
            if(added) it->second = &genres[name_of(g)];
            if(it->second->empty() || it->second->back() != e) it->second->push_back(e);
        }
    }

    const auto put = [&](std::string key, std::string arg, const List &list, SortBy by) {
        // The first one comes right under the highlights: it goes on from them.
        List rest;
        if(rows.empty()) for(const EntryRef *e : list) if(std::find(highlights.begin(), highlights.end(), *e) == highlights.end()) rest.push_back(e);
        rows.push_back({std::move(key), std::move(arg), First(rest.size() >= kMinItems ? rest : list, kRowItems, [by](const Entry &a, const Entry &b) { return SortsBefore(by, a, a.release_date, b, b.release_date); }),
            static_cast<s32>(list.size())});
    };
    const auto add = [&](std::string key, std::string arg, const List &list, SortBy by) { if(list.size() >= kMinItems) put(std::move(key), std::move(arg), list, by); };

    // The first row is the chosen order itself; the best and the newest are always there.
    if(order == SortBy::NameAsc || order == SortBy::NameDesc) add(SortKey(order), "", all, order);
    else if(order == SortBy::Largest || order == SortBy::Smallest) add(SortKey(order), "", sized, order);
    else if(order == SortBy::Oldest) add(SortKey(order), "", dated, order);
    else if(order == SortBy::WorstRated) add(SortKey(order), "", rated, order);
    if(order == SortBy::Newest) add("discover.recent", "", dated, SortBy::Newest);
    add("discover.best", "", rated, SortBy::BestRated);
    if(order != SortBy::Newest) add("discover.recent", "", dated, SortBy::Newest);
    for(const auto &o : Frequent(origins, kMinItems, 2)) add("discover.from", o, origins[o], order);
    std::size_t shown = 0;
    for(const char *g : kMainGenres) {
        const auto it = genres.find(name_of(g));
        if(it == genres.end()) continue;
        if(it->second.size() >= kMinItems) ++shown;
        add("", it->first, it->second, order);
        genres.erase(it);
    }
    // Homebrews have none of those: what they have the most.
    genres.erase(name_of("Other"));
    if(shown < kFewGenres) for(const auto &g : Frequent(genres, kMinItems, kFewGenres - shown)) add("", g, genres[g], order);
    if(rows.empty() && !all.empty()) put("discover.catalog", "", all, order);
}

void DiscoverTab::Tick() {
    auto now_at = revisions_;
    for(const Source s : kSources) now_at[static_cast<std::size_t>(s)] = sv_.catalog->Revision(s);
    if(now_at != revisions_) {
        revisions_ = now_at;
        Rebuild();
        panel_.Refresh();
    }

    const double now = motion::Now(), dt = last_tick_ < 0 ? 0 : std::min(now - last_tick_, 0.1);
    last_tick_ = now;
    if(hold_ > 0) --hold_;
    updates_.Tick();
    if(highlights_.empty()) return;
    WatchUpdates();
    // What waits for the user stays until something is done about it.
    const bool waits = Offers(shown_) && sv_.updates->Left() > 0;
    if(waits || area_ == Area::List || HasOverlay()) slide_ = 0;
    else if(stay_top_ && area_ == Area::Button && (slide_ += dt) >= kSlideTime) {
        slide_ = 0;
        shown_ = (shown_ + 1) % Slides();
    }
    const EntryRef art = Offers(shown_) ? sv_.updates->All().front().item : Slide(shown_);
    if(!art_ || art_offer_ != Offers(shown_) || art_->icon_url != art->icon_url || art_->url != art->url) {
        old_art_   = art_;
        old_offer_ = art_offer_;
        art_       = art;
        art_offer_ = Offers(shown_);
        art_start_ = now;
    }
}

void DiscoverTab::OnEnter() {
    slide_ = 0;
    last_tick_ = -1;
    updates_.Close();
    on_other_ = false;
    if(area_ != Area::Rails) ToTop();
}

void DiscoverTab::ToTop() {
    stay_top_ = true;
    area_     = Area::Button;
    rail_     = 0;
    on_see_   = false;
    if(offered_) shown_ = 0;
}

// The updates come a little after the screen, once the console has been read, and leave when
// they are done. Who is already looking at something keeps it.
void DiscoverTab::WatchUpdates() {
    const bool now = !sv_.updates->All().empty();
    if(now == offered_) return;
    offered_ = now;
    on_see_  = false;
    hold_    = 30;
    if(now && !touched_) shown_ = 0;
    else shown_ = std::clamp(shown_ + (now ? 1 : -1), 0, Slides() - 1);
}

void DiscoverTab::OpenSlide() {
    if(hold_ > 0) return;
    if(!Offers(shown_)) sv_.shell->OpenDetails(Slide(shown_));
    else if(on_see_ && area_ == Area::Button) updates_.Show();
    else if(area_ == Area::Button) updates_.StartAll();
    else updates_.Show();
}

s32 DiscoverTab::Showing() const {
    const auto s = ParseSource(sv_.config->discover);
    return s ? 1 + static_cast<s32>(*s) : 0;
}

void DiscoverTab::Show(s32 i) {
    if(i == Showing()) return;
    sv_.config->discover = i == 0 ? "" : SourceKey(kSources[static_cast<std::size_t>(i - 1)]);
    Restart();
}

void DiscoverTab::SetOrder(SortBy by) {
    if(by == Order()) return;
    sv_.config->discover_order = by == Showcase::kFirstOrder ? "" : SortKey(by);
    Restart();
}

void DiscoverTab::Restart() {
    if(!sv_.config->Save()) sv_.shell->Toast(tr("settings.save_failed"));
    highlights_.clear();
    rails_.clear();
    shown_ = 0;
    slide_ = 0;
    ToTop();
    Rebuild();
}

void DiscoverTab::OpenPanel() {
    panel_.Show([this] {
        FilterPanel::Page p{tr("discover.show"), {{tr("discover.all"), 0, Showing() == 0}}, true};
        for(const Source s : kSources) {
            const s32 n = static_cast<s32>(sv_.catalog->AllFiles(s).size());
            p.options.front().count += n;
            p.options.push_back({TabName(s), n, Showing() == 1 + static_cast<s32>(s)});
        }
        return std::vector<FilterPanel::Page>{std::move(p), OrderPage(Order(), true)};
    }, [this](s32 page, s32 i) { panel_.Close(); if(page == 0) Show(i); else SetOrder(static_cast<SortBy>(i)); }, [](s32) {});
}

EntryRef DiscoverTab::Ambient() const {
    if(highlights_.empty()) return nullptr;
    if(area_ == Area::Rails && rail_ < static_cast<s32>(rails_.size()) && !rails_[rail_].items.empty()) return rails_[rail_].items[rails_[rail_].sel];
    return Offers(shown_) ? sv_.updates->All().front().item : Slide(shown_);
}

void DiscoverTab::Rebuild() {
    const EntryRef shown = !highlights_.empty() && shown_ < Slides() && !Offers(shown_) ? Slide(shown_) : nullptr;
    const std::vector<Rail> old = std::move(rails_);
    highlights_.clear();
    rails_.clear();

    std::array<std::vector<EntryRef>, kSourceCount> lists;
    for(const Source s : kSources) if(Shows(s)) lists[static_cast<std::size_t>(s)] = sv_.catalog->AllFiles(s);
    Showcase show(std::move(lists), Order());
    highlights_ = std::move(show.highlights);
    for(auto &row : show.rows) {
        Rail r;
        r.title = row.key.empty() ? row.arg : trf(row.key, {row.arg});
        r.items = std::move(row.items);
        r.total = row.total;
        rails_.push_back(std::move(r));
    }

    // Keep positions when another catalog arrives or the language changes.
    // A row untouched stays at its start, unless it is where the user is.
    const s32 was = rail_;
    for(std::size_t i = 0; i < old.size(); ++i) {
        auto row = std::find_if(rails_.begin(), rails_.end(), [&](const Rail &r) { return r.title == old[i].title; });
        if(row == rails_.end() && i < rails_.size() && std::none_of(old.begin(), old.end(), [&](const Rail &r) { return r.title == rails_[i].title; }))
            row = rails_.begin() + static_cast<std::ptrdiff_t>(i);  // the same in another language
        if(row == rails_.end()) continue;
        const bool here = area_ == Area::Rails && was == static_cast<s32>(i);
        if(here) rail_ = static_cast<s32>(row - rails_.begin());
        if(here) stay_top_ = rail_ == 0;  // only the first is seen under the highlight
        if(old[i].items.empty() || (old[i].sel == 0 && !here)) continue;
        const Entry &item = *old[i].items[old[i].sel];
        for(std::size_t j = 0; j < row->items.size(); ++j)
            if(SameItem(*row->items[j], item)) { row->Move(static_cast<s32>(j)); break; }
    }
    shown_ = 0;
    if(!highlights_.empty()) for(s32 i = 0; i < Slides(); ++i) if(shown && !Offers(i) && SameItem(*Slide(i), *shown)) shown_ = i;
    if(rail_ >= static_cast<s32>(rails_.size())) ToTop();
}

bool DiscoverTab::Loading() const {
    return highlights_.empty() && std::any_of(kSources.begin(), kSources.end(), [this](Source s) { return Shows(s) && sv_.catalog->Current(s).state == State::Loading; });
}

std::optional<Source> DiscoverTab::Failed() const {
    for(const Source s : kSources) if(Shows(s) && sv_.catalog->Current(s).state == State::Error) return s;
    return std::nullopt;
}

bool DiscoverTab::CanFilter() const {
    return !highlights_.empty() || Showing() != 0 || std::any_of(kSources.begin(), kSources.end(), [this](Source s) { return InUse(s); });
}

void DiscoverTab::MessageAction() {
    bool any = false;
    for(const Source s : kSources) if(InUse(s)) { any = true; sv_.catalog->Retry(s); }
    if(!any) sv_.shell->GoTo(Tab::Settings);
}

void DiscoverTab::OnButton(u64 k) {
    if(panel_.Open()) { panel_.OnButton(k); return; }
    if(updates_.Open()) { updates_.OnButton(k); return; }
    touched_ = true;
    if(k & key::X) { if(CanFilter()) OpenPanel(); return; }
    if(Loading()) return;
    if(highlights_.empty()) {
        const auto failed = Failed();
        if(k & key::A) { if(failed && on_other_) sv_.shell->OpenStores(*failed); else MessageAction(); }
        else if(k & (key::Up | key::Down)) on_other_ = failed && (k & key::Down);
        return;
    }
    if(k & key::B) { ToTop(); return; }

    const s32 n = Slides();
    switch(area_) {
        case Area::Button:
            if(k & key::A) OpenSlide();
            else if((k & key::Right) && Offers(shown_) && !on_see_) on_see_ = true;
            else if((k & key::Left) && on_see_) on_see_ = false;
            else if(k & key::Right) { area_ = Area::List; on_see_ = false; }
            else if((k & key::Down) && !rails_.empty()) { area_ = Area::Rails; rail_ = 0; }
            break;
        case Area::List:
            if(k & key::A) OpenSlide();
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
    if(panel_.Open()) { panel_.OnTap(x, y); return; }
    if(updates_.Open()) { updates_.OnTap(x, y); return; }
    touched_ = true;
    if(Loading()) return;
    if(highlights_.empty()) {
        if(MessageButton().Has(x, y)) MessageAction();
        else if(const auto failed = Failed(); failed && OtherButton().Has(x, y)) sv_.shell->OpenStores(*failed);
        return;
    }
    if(stay_top_) {
        if(PanelBox().Has(x, y)) {
            area_ = Area::Button;
            // Only the button starts anything: the rest of the panel shows what there is.
            on_see_ = Offers(shown_) && !ButtonBox().Has(x, y);
            OpenSlide();
            return;
        }
        for(s32 i = 0; i < Slides(); ++i) {
            if(!ListBox(i).Has(x, y)) continue;
            area_  = Area::List;
            shown_ = i;
            OpenSlide();
            return;
        }
        if(rails_.empty()) return;
        if(const EntryRef e = rails_[0].Hit(TopRailY(), x, y)) { area_ = Area::Rails; rail_ = 0; sv_.shell->OpenDetails(e); }
        return;
    }
    const s32 first = FirstRail();
    for(s32 i = 0; i < 3 && first + i < static_cast<s32>(rails_.size()); ++i) {
        if(y >= Bottom()) return;
        if(const EntryRef e = rails_[first + i].Hit(RailY(i), x, y)) {
            if(i < 2) rail_ = std::max(1, first + i);
            sv_.shell->OpenDetails(e);
            return;
        }
    }
}

void DiscoverTab::OnDrag(s32 dx, s32 dy) {
    if(panel_.Open()) { panel_.OnDrag(dy); return; }
    if(updates_.Open()) { updates_.OnDrag(dy); return; }
    touched_ = true;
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
    if(!Loading()) {
        const bool start = !highlights_.empty() && area_ == Area::Button && !on_see_ && Offers(shown_) && sv_.updates->Left() > 0;
        h.push_back({glyph::A, tr(highlights_.empty() ? "hints.select_ok" : start ? "updates.update" : "hints.open")});
    }
    // The choice is written here, because nothing else on the screen tells it.
    if(CanFilter()) h.push_back({glyph::X, Showing() == 0 ? tr("list.filters") : trf("list.filters_n", {TabName(kSources[static_cast<std::size_t>(Showing() - 1)])})});
    if(Loading()) return h;
    if(area_ != Area::Button) h.push_back({glyph::B, tr("hints.top")});
    return h;
}

// The covers are square: the blurred one fills the panel and the sharp one comes
// out of it on the right.
// |only_light|: without the sharp one.
void DiscoverTab::DrawArt(Canvas &c, const Entry &e, float alpha, bool only_light) {
    if(alpha <= 0) return;
    const Box panel = PanelBox();
    const float ready = sv_.covers->Fade(e.icon_url, CoverStore::Size::Blur);
    if(SDL_Texture *blur = BlurOf(*sv_.covers, e.icon_url)) c.Image(blur, panel.x, panel.y, panel.w, panel.h, 20, alpha * ready);
    if(only_light) return;
    SDL_Texture *tex = sv_.covers->Get(e.icon_url, CoverStore::Size::Large);
    float fade = sv_.covers->Fade(e.icon_url, CoverStore::Size::Large);
    if(!tex) { tex = sv_.covers->Get(e.icon_url, CoverStore::Size::Thumb); fade = sv_.covers->Fade(e.icon_url, CoverStore::Size::Thumb); }
    c.ImageFadeLeft(tex, panel.x + panel.w - 640, panel.y, 640, panel.h, 20, 0.42f, alpha * fade);
}

// The apps to update, side by side with the first one in front, and what will change.
void DiscoverTab::DrawOffer(Canvas &c) {
    const auto &all = sv_.updates->All();
    const s32 n = static_cast<s32>(all.size()), left = static_cast<s32>(sv_.updates->Left());
    const Box panel = PanelBox();
    static constexpr struct { s32 dx, size; float alpha; } kFan[] = {{0, 290, 1}, {-156, 216, 0.8f}, {156, 216, 0.8f}, {-244, 150, 0.5f}, {244, 150, 0.5f}};
    const s32 cx = panel.x + panel.w - 340, cy = panel.y + panel.h / 2;
    for(s32 i = std::min<s32>(n, std::size(kFan)) - 1; i >= 0; --i) {
        const auto &f = kFan[i];
        const Canvas::Layer rise = Rise(c, art_start_, 1 + i, 24);
        const Box b{cx + f.dx - f.size / 2, cy - f.size / 2, f.size, f.size};
        c.Shadow(b.x, b.y, b.w, b.h, 18, 30, 0.6f);
        c.RoundRect(b.x, b.y, b.w, b.h, 18, kRaised);
        const Canvas::Layer dim(c, f.alpha);
        DrawCover(c, *sv_.covers, *all[static_cast<std::size_t>(i)].item, b, 18);
    }

    std::array<s32, kSourceCount> kinds{};
    for(const auto &u : all) ++kinds[static_cast<std::size_t>(u.item->source)];
    const auto kind = [&](Source s) { const s32 k = kinds[static_cast<std::size_t>(s)]; return k == 0 ? "" : TabName(s) + " " + std::to_string(k); };
    {
        const std::string text = JoinDot({kind(Source::Games), kind(Source::Ports), kind(Source::Homebrew)});
        const Canvas::Layer rise = Rise(c, art_start_, 0, 18);
        const s32 w = c.Width(text, kSmall) + 40;
        c.Glass(96, 164, w, 46, 23, 0.4f);
        c.TextCenter(96, 164, w, 46, text, kSmall, kText);
    }
    constexpr s32 kW = 620;
    {
        const Canvas::Layer rise = Rise(c, art_start_, 1, 18);
        c.TextFit(96, 222, kW, left == 0 ? tr("updates.on_the_way") : n == 1 ? tr("updates.found_one") : trf("updates.found", {std::to_string(n)}), kTitle, kText);
        const auto bytes = sv_.updates->LeftBytes();
        c.TextFit(96, 284, kW, left == 0 ? tr("updates.on_the_way_text") : JoinDot({tr("updates.why"), bytes ? pinx::app::HumanSize(bytes) : ""}), kSmall, kText2);
    }
    const Canvas::Layer rise = Rise(c, art_start_, 2, 18);
    constexpr s32 kRow = 40;
    const s32 y0 = 334, room = (ButtonBox().y - 20 - y0) / kRow, rows = n <= room ? n : room - 1;
    for(s32 i = 0; i < rows; ++i) {
        const auto &u = all[static_cast<std::size_t>(i)];
        const s32 y = y0 + kRow * i;
        const std::string now = UpdatePanel::Situation(sv_, u);
        s32 right = 96 + kW;
        if(!now.empty()) right -= c.TextRight(right, y, c.Fit(now, kSmall, 330), kSmall, kText2);
        else {
            right -= c.TextRight(right, y, c.Fit(u.to, kSmall, 170), kSmall, kText);
            right -= c.TextRight(right, y, c.Fit(u.from, kSmall, 150) + "  \xE2\x86\x92  ", kSmall, kText3);
        }
        c.TextFit(96, y, right - 96 - 24, u.item->name, kSmall, kText);
    }
    if(rows < n) c.Text(96, y0 + kRow * rows, trf("updates.more", {std::to_string(n - rows)}), kSmall, kText2);

    const bool here = area_ == Area::Button;
    DrawButton(c, ButtonBox(), tr(left == 0 ? "updates.see" : n == 1 ? "updates.update" : "updates.all"), ButtonStyle::Primary, here && !on_see_);
    DrawButton(c, SeeBox(), tr("updates.list"), ButtonStyle::Secondary, here && on_see_);
}

void DiscoverTab::DrawHighlight(Canvas &c, const Entry &e) {
    {
        const std::string kind = JoinDot({KindName(e.source), e.genre});
        const Canvas::Layer rise = Rise(c, art_start_, 0, 18);
        const std::string &fit = c.Fit(kind, kSmall, 720);
        const s32 w = c.Width(fit, kSmall) + 40;
        c.Glass(96, 164, w, 46, 23, 0.4f);
        c.TextCenter(96, 164, w, 46, fit, kSmall, kText);
    }
    s32 y = 222;
    { const Canvas::Layer rise = Rise(c, art_start_, 1, 18); y += 58 * c.TextWrap(96, y, 760, 2, e.name, kTitle, kText) + 12; }
    {
        const Canvas::Layer rise = Rise(c, art_start_, 2, 18);
        c.TextFit(96, y, 760, JoinDot({ScoreText(e), e.release_date ? std::to_string(e.release_date / 10000) : "",
            e.size ? pinx::app::HumanSize(e.size) : "", e.publisher}), kSmall, kText2);
    }
    { const Canvas::Layer rise = Rise(c, art_start_, 3, 18); c.TextWrap(96, y + 46, 720, 3, e.description, kSmall, kText); }
    DrawButton(c, ButtonBox(), tr("discover.view"), ButtonStyle::Primary, area_ == Area::Button);
}

void DiscoverTab::DrawTop(Canvas &c) {
    using namespace motion;
    const Box panel = PanelBox();
    c.Glass(panel.x, panel.y, panel.w, panel.h, 20);
    const float t = EaseInOut(Progress(art_start_, 0.6));
    if(old_art_ && t < 1) DrawArt(c, *old_art_, 1, old_offer_);
    if(art_) DrawArt(c, *art_, old_art_ ? t : 1, art_offer_);
    c.FadeRight(panel.x, panel.y, 1060, panel.h, 20, {0, 0, 0, 225});
    c.Capture();

    if(Offers(shown_)) DrawOffer(c);
    else DrawHighlight(c, *Slide(shown_));

    for(s32 i = 0; i < Slides(); ++i) {
        const Box b = ListBox(i);
        const bool on = area_ == Area::List && i == shown_;
        if(i == shown_) DrawTile(c, b, 18, on);
        if(Offers(i)) {
            const s32 n = static_cast<s32>(sv_.updates->All().size());
            c.RoundRect(b.x + 12, b.y + (b.h - 72) / 2, 72, 72, 10, kText);
            c.TextCenter(b.x + 12, b.y + (b.h - 72) / 2, 72, 72, n > 99 ? "99+" : std::to_string(n), kHead, kOnLight);
            const std::string &label = tr(sv_.updates->All().size() == 1 ? "updates.title_one" : "updates.title");
            c.TextWrap(b.x + 100, b.y + (b.h - 4 - 37 * static_cast<s32>(c.Wrap(label, kSmall, 300, 2).lines.size())) / 2, 300, 2, label, kSmall, kText);
            continue;
        }
        const Entry &item = *Slide(i);
        DrawCover(c, *sv_.covers, item, {b.x + 12, b.y + (b.h - 72) / 2, 72, 72}, 10);
        const std::string score = ScoreText(item);
        const s32 w = score.empty() ? 300 : 300 - 16 - c.TextRight(b.x + b.w - 16, b.y + (b.h - 41) / 2, score, kSmall, i == shown_ ? kText : kText2);
        const s32 lines = static_cast<s32>(c.Wrap(item.name, kSmall, w, 2).lines.size());
        c.TextWrap(b.x + 100, b.y + (b.h - 4 - 37 * lines) / 2, w, 2, item.name, kSmall, i == shown_ ? kText : kText2);
        if(i == shown_ && area_ == Area::Button) c.Bar(b.x + 20, b.y + b.h - 7, 376, 3, slide_ / kSlideTime);
    }
}

void DiscoverTab::Draw(Canvas &c) {
    if(Loading()) {
        const Box panel = PanelBox();
        c.Skeleton(panel.x, panel.y, panel.w, panel.h, 20);
        c.Text(96, 168, tr("browse.loading"), kSmall, kText2);
        for(s32 i = 0; i < 5; ++i) { const Box b = ListBox(i); c.Skeleton(b.x, b.y, b.w, b.h, 18); }
        for(s32 i = 0; i < 8; ++i)
            c.Skeleton(kMargin + i * Rail::kStep, TopRailY() + Rail::kCoverDy, Rail::kSize, Rail::kSize, 14);
        return;
    }
    if(highlights_.empty()) {
        const auto failed = Failed();
        if(std::none_of(kSources.begin(), kSources.end(), [this](Source s) { return InUse(s); }))
            DrawMessage(c, Showing() == 0 ? tr("state.nosource_any") : trf("state.nosource_title", {TabName(kSources[static_cast<std::size_t>(Showing() - 1)])}), tr("state.nosource_text"), tr("state.open_settings"));
        else if(failed) {
            const auto &l = sv_.catalog->Current(*failed);
            DrawMessage(c, tr("state.error_title"), ErrorText(l.error, l.error_text), tr("state.retry"), true, tr("state.open_settings"), on_other_);
        } else
            DrawMessage(c, tr("state.empty_title"), tr("discover.empty"), tr("state.retry"));
        return;
    }
    // Highlight and rows are one long page that slides.
    const s32 y0 = static_cast<s32>(scroll_.To(static_cast<float>(stay_top_ ? TopRailY() : RailY(0) - 372 * FirstRail()), 11));
    if(y0 > RailY(0) - 372) {
        const float gone = static_cast<float>(TopRailY() - y0) / 420;
        const Canvas::Layer away(c, 1 - gone, 0, static_cast<float>(y0 - TopRailY()));
        if(gone < 1) DrawTop(c);
    }
    for(s32 i = 0; i < static_cast<s32>(rails_.size()); ++i) {
        const s32 y = y0 + 372 * i;
        if(y > -300 && y < Bottom()) rails_[i].Draw(c, *sv_.covers, y, area_ == Area::Rails && i == rail_);
    }
    if(!stay_top_) c.FadeDown(0, Bottom() - 48, kScreenW, 48, kBg);
}

}
