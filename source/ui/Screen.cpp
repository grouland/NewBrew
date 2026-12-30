#include <ui/Screen.hpp>

#include <install/NcmWrapper.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <cstdio>
#include <map>
#include <set>
#include <sys/statvfs.h>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <ui/UpdateStore.hpp>
#include <ui/TestInput.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

void DrawButton(Canvas &c, const Box &b, const std::string &label, ButtonStyle style, bool focused) {
    const float x = static_cast<float>(b.x) + static_cast<float>(b.w) / 2, y = static_cast<float>(b.y) + static_cast<float>(b.h) / 2;
    const Canvas::Layer press(c, 1, 0, 0, focused ? c.PressScale() : 1, x, y);
    if(style == ButtonStyle::Primary) {
        if(focused) c.Halo(b.x, b.y, b.w, b.h, 14);
        c.RoundRect(b.x, b.y, b.w, b.h, 14, kText);
    } else {
        const Canvas::Layer off(c, style == ButtonStyle::Disabled ? 0.55f : 1);
        c.Glass(b.x, b.y, b.w, b.h, 14, focused ? 1 : 0.35f);
        if(focused) c.Focus(b.x, b.y, b.w, b.h, 14);
    }
    c.TextCenter(b.x + 12, b.y, b.w - 24, b.h, label, kBody, style == ButtonStyle::Primary ? kOnLight : style == ButtonStyle::Secondary ? kText : kText2);
}

void DrawProgressButton(Canvas &c, const Box &b, const Transfer &t, bool focused) {
    const Canvas::Layer press(c, 1, 0, 0, focused ? c.PressScale() : 1, static_cast<float>(b.x) + static_cast<float>(b.w) / 2, static_cast<float>(b.y) + static_cast<float>(b.h) / 2);
    c.Glass(b.x, b.y, b.w, b.h, 14, focused ? 1 : 0.35f);
    if(const s32 full = static_cast<s32>(b.w * std::clamp(t.Overall(), 0.0, 1.0)); full > 0) {
        c.Clip(b.x, b.y, full, b.h);
        c.RoundRect(b.x, b.y, b.w, b.h, 14, {255, 255, 255, 56});
        c.Unclip();
    }
    if(focused) c.Focus(b.x, b.y, b.w, b.h, 14);
    const s32 y = b.y + (b.h - 41) / 2;
    const std::string left = FormatTime(t.seconds_left);
    const s32 room = b.w - 56 - (left.empty() ? 0 : c.TextRight(b.x + b.w - 28, y, left, kBody, kText) + 20);
    const std::string step = StepPercent(t);
    c.TextFit(b.x + 28, y, room, c.Width(step, kBody) <= room ? step : PercentText(t), kBody, kText);
}

void DrawPill(Canvas &c, const Box &b, const std::string &label, PillStyle style, bool focused) {
    const bool on = style == PillStyle::On || focused;
    c.Glass(b.x, b.y, b.w, b.h, b.h / 2, on ? 1 : style == PillStyle::Action ? 0.35f : 0);
    if(focused) c.Focus(b.x, b.y, b.w, b.h, b.h / 2);
    c.TextCenter(b.x + 12, b.y, b.w - 24, b.h, label, kSmall, on || style == PillStyle::Action ? kText : kText2);
}

void DrawTile(Canvas &c, const Box &b, s32 radius, bool focused, bool outline) {
    const std::uint64_t id = 0x7100000000000000ULL ^ (static_cast<std::uint64_t>(b.x) << 32) ^ static_cast<std::uint64_t>(b.y);
    c.Glass(b.x, b.y, b.w, b.h, radius, c.Hot(id, focused));
    if(!focused) return;
    c.Glare(b.x, b.y, b.w, b.h, radius, c.HotAge(id));
    if(outline) c.Focus(b.x, b.y, b.w, b.h, radius);
}

SDL_Texture *BlurOf(CoverStore &covers, const std::string &url) {
    if(url.empty() || !covers.Get(url, CoverStore::Size::Thumb)) return nullptr;
    return covers.Get(url, CoverStore::Size::Blur);
}

Canvas::Layer Rise(Canvas &c, double start, int i, float dy) {
    const float t = motion::EaseOut(motion::Progress(start, 0.5, 0.05 * i));
    return Canvas::Layer(c, t, 0, (1 - t) * dy);
}

// There is no cover to come: the name in its place.
static void DrawNoCover(Canvas &c, const Entry &e, const Box &b, s32 radius) {
    c.Gradient(b.x, b.y, b.w, b.h, radius, kNoCoverTop, kNoCoverEnd);
    if(b.w < 180) return;
    const auto lines = c.Wrap(e.name, kSmall, b.w - 40, 3).lines;
    s32 y = b.y + (b.h - 37 * static_cast<s32>(lines.size())) / 2;
    for(const auto &line : lines) { c.TextCenter(b.x + 20, y, b.w - 40, 37, line, kSmall, kText2); y += 37; }
}

void DrawCover(Canvas &c, CoverStore &covers, const Entry &e, const Box &b, s32 radius, CoverStore::Size size) {
    const bool alternate = !e.alternate_icon_url.empty() && (e.icon_url.empty() || covers.Failed(e.icon_url, size));
    const std::string &url = alternate ? e.alternate_icon_url : e.icon_url;
    SDL_Texture *tex = covers.Get(url, size);
    float fade = covers.Fade(url, size);
    // While the main one is tried again, the other stays.
    if(!tex && !alternate && !e.alternate_icon_url.empty() && (tex = covers.Ready(e.alternate_icon_url, size))) fade = 1;
    if(!tex || fade < 1) {
        const auto none = [&](const std::string &u) { return u.empty() || covers.Missed(u, size); };
        // Under the large one while it loads: the thumbnail, or the placeholder.
        SDL_Texture *thumb = size == CoverStore::Size::Large ? covers.Get(url, CoverStore::Size::Thumb) : nullptr;
        if(thumb) c.Image(thumb, b.x, b.y, b.w, b.h, radius);
        else if(!tex && !e.is_directory && none(e.icon_url) && none(e.alternate_icon_url)) DrawNoCover(c, e, b, radius);
        else c.RoundRect(b.x, b.y, b.w, b.h, radius, kRaised);
    }
    if(tex) {
        c.Image(tex, b.x, b.y, b.w, b.h, radius, fade);
    } else if(e.is_directory) {
        const s32 s = std::min(96, b.w * 2 / 3);
        c.DrawIcon(Icon::Folder, b.x + (b.w - s) / 2, b.y + (b.h - s) / 2, s, kText3);
    }
}

void DrawCard(Canvas &c, CoverStore &covers, const Entry &e, const Box &b, s32 radius, bool focused) {
    const auto id = reinterpret_cast<std::uintptr_t>(&e) ^ (static_cast<std::uint64_t>(b.y) << 48);
    const float hot = c.Hot(id, focused);
    const Canvas::Layer lift(c, 1, 0, -4 * hot, 1 + 0.025f * hot, static_cast<float>(b.x) + static_cast<float>(b.w) / 2, static_cast<float>(b.y) + static_cast<float>(b.h) / 2);
    c.Shadow(b.x, b.y, b.w, b.h, radius, 26, 0.75f * hot);
    if(e.is_directory) {
        c.Glass(b.x, b.y, b.w, b.h, radius, 0.2f + 0.6f * hot);
        c.DrawIcon(Icon::Folder, b.x + (b.w - 96) / 2, b.y + (b.h - 96) / 2, 96, kText2);
    } else {
        DrawCover(c, covers, e, b, radius);
    }
    if(!focused) return;
    c.Glare(b.x, b.y, b.w, b.h, radius, c.HotAge(id));
    c.Focus(b.x, b.y, b.w, b.h, radius);
}

void DrawBadge(Canvas &c, s32 x, s32 y, const std::string &text, bool light) {
    const s32 w = c.Width(text, kBadge) + 20;
    c.RoundRect(x + 8, y + 8, w, 36, 10, light ? kText : Color{13, 13, 15, 205});
    c.TextCenter(x + 8, y + 8, w, 36, text, kBadge, light ? kOnLight : kText);
}

std::string ScoreText(const Entry &e) { return e.score == 0 ? "" : "★ " + std::to_string(e.score); }

void DrawScore(Canvas &c, const Box &cover, const Entry &e) {
    const std::string text = ScoreText(e);
    if(!text.empty()) DrawBadge(c, cover.x + cover.w - c.Width(text, kBadge) - 36, cover.y, text);
}

void Dialog::Ask(std::string title, std::string text, std::vector<std::string> options, std::function<void(s32)> answer, s32 start) {
    title_   = std::move(title);
    text_    = std::move(text);
    options_ = std::move(options);
    answer_  = std::move(answer);
    sel_ = main_ = start < 0 ? static_cast<s32>(options_.size()) - 1 : start;
    area_    = {};
}

Box Dialog::Button(s32 i) const {
    const s32 n = static_cast<s32>(options_.size());
    return {area_.x + 48, area_.y + area_.h - 28 - kStep * (n - i), area_.w - 96, 72};
}

void Dialog::Pick(s32 i) {
    const bool out = i == static_cast<s32>(options_.size()) - 1;
    const auto answer = answer_;  // it may ask something else
    Close();
    if(!out) answer(i);
}

void Dialog::OnButton(u64 k) {
    const s32 n = static_cast<s32>(options_.size());
    if(k & key::B) Close();
    else if(k & key::A) Pick(sel_);
    else if((k & key::Up) && sel_ > 0) --sel_;
    else if((k & key::Down) && sel_ < n - 1) ++sel_;
}

void Dialog::OnTap(s32 x, s32 y) {
    if(area_.w == 0) return;  // not on screen yet
    for(s32 i = 0; i < static_cast<s32>(options_.size()); ++i) if(Button(i).Has(x, y)) { Pick(i); return; }
    if(!area_.Has(x, y)) Close();
}

void Dialog::Draw(Canvas &c) {
    const s32 n = static_cast<s32>(options_.size());
    const auto lines = c.Wrap(text_, kBody, 768, 8).lines;
    const s32 h = 108 + 41 * static_cast<s32>(lines.size()) + 28 + kStep * n + 28;
    area_ = {528, (kScreenH - h) / 2, 864, h};

    const float t = c.Enter();
    const Canvas::Layer pop(c, t, 0, 0, 0.94f + 0.06f * t, 960, 540);
    c.Shadow(area_.x, area_.y, area_.w, area_.h, 22, 48, 0.6f);
    c.Glass(area_.x, area_.y, area_.w, area_.h, 22, 0.25f);
    c.TextFit(area_.x + 48, area_.y + 32, 768, title_, kTitle, kText);
    for(std::size_t i = 0; i < lines.size(); ++i)
        c.Text(area_.x + 48, area_.y + 104 + 41 * static_cast<s32>(i), lines[i], kBody, kText2);
    for(s32 i = 0; i < n; ++i)
        DrawButton(c, Button(i), options_[i], i == main_ ? ButtonStyle::Primary : ButtonStyle::Secondary, i == sel_);
}

void DrawMessage(Canvas &c, const std::string &title, const std::string &text, const std::string &button, bool focused,
                 const std::string &other, bool on_other) {
    c.TextCenter(kMargin, 400, Right() - kMargin, 61, title, kTitle, kText);
    const auto lines = c.Wrap(text, kBody, 1100, 2).lines;
    for(std::size_t i = 0; i < lines.size(); ++i)
        c.TextCenter((kMargin + Right()) / 2 - 550, 476 + 41 * static_cast<s32>(i), 1100, 41, lines[i], kBody, kText2);
    if(!button.empty()) DrawButton(c, MessageButton(), button, ButtonStyle::Primary, focused && !on_other);
    if(!other.empty()) DrawButton(c, OtherButton(), other, ButtonStyle::Secondary, focused && on_other);
}

void Rail::Draw(Canvas &c, CoverStore &covers, s32 y0, bool focused, const std::string &empty_text) const {
    const s32 w = c.TextFit(kMargin, y0 - 6, 1400, title, kHead, kText);
    c.Text(kMargin + w + 20, y0 + 3, std::to_string(std::max<std::size_t>(items.size(), total)), kSmall, kText3);
    if(items.empty()) {
        c.Text(kMargin, y0 + kCoverDy, empty_text, kBody, kText2);
        return;
    }
    const s32 n = static_cast<s32>(items.size());
    const s32 off = static_cast<s32>(scroll.To(static_cast<float>(first * kStep), 20));
    const Canvas::Layer move(c, 1, static_cast<float>(-off));
    const s32 from = std::max(0, (off - kMargin) / kStep), to = std::min(n, (off + kScreenW) / kStep + 1);
    // The focused one last: it covers its neighbors.
    for(const bool top : {false, true}) for(s32 i = from; i < to; ++i) {
        const bool on = focused && i == sel;
        if(on != top) continue;
        const Entry &e = *items[i];
        const s32 x = kMargin + i * kStep, y = y0 + kCoverDy;
        DrawCard(c, covers, e, {x, y, kSize, kSize}, 14, on);
        DrawScore(c, {x, y, kSize, kSize}, e);
        if(on) c.TextSlide(x, y0 + kNameDy, kSize, e.name, kSmall, kText);
        else c.TextFit(x, y0 + kNameDy, kSize, e.name, kSmall, kText2);
    }
}

bool Rail::Move(s32 d) {
    const s32 to = sel + d;
    if(to < 0 || to >= static_cast<s32>(items.size())) return false;
    sel   = to;
    first = std::clamp(first, sel - kVisible + 1, sel);
    return true;
}

void Rail::Scroll(s32 d) {
    first = std::clamp(first + d, 0, std::max(0, static_cast<s32>(items.size()) - kVisible));
    sel   = std::clamp(sel, first, std::max(first, std::min(first + kVisible, static_cast<s32>(items.size())) - 1));
}

EntryRef Rail::Hit(s32 y0, s32 x, s32 y) {
    if(y < y0 + kCoverDy || y >= y0 + kNameDy + 37 || x < kMargin) return nullptr;
    const s32 col = (x - kMargin) / kStep, i = first + col;
    if((x - kMargin) % kStep >= kSize || i >= static_cast<s32>(items.size())) return nullptr;
    sel   = i;
    first = std::clamp(first, sel - kVisible + 1, sel);
    return items[i];
}

// Which of two has the better cover to stand for others.
static bool Better(const Entry &a, const Entry &b) {
    return a.score != b.score ? a.score > b.score : a.release_date != b.release_date ? a.release_date > b.release_date : a.key < b.key;
}

EntryRef BestRated(const CatalogStore &catalog) {
    static std::array<std::uint32_t, kSourceCount> read{};
    static EntryRef best;
    std::array<std::uint32_t, kSourceCount> now{};
    for(const Source s : kSources) now[static_cast<std::size_t>(s)] = catalog.Revision(s);
    if(now == read) return best;
    read = now;
    best = nullptr;
    for(const Source s : kSources)
        for(const auto &e : catalog.AllFiles(s)) if(!e->icon_url.empty() && (!best || Better(*e, *best))) best = e;
    return best;
}

std::vector<GenreTile> TopGenres(const SourceLists &lists, std::size_t max) {
    std::map<std::string, std::vector<const EntryRef *>> all;
    for(const auto *list : lists) for(const auto &e : *list) for(const auto &g : e->genres) all[g].push_back(&e);
    std::vector<GenreTile> out;
    for(const auto &[name, items] : all) out.push_back({name, static_cast<s32>(items.size()), nullptr});
    std::stable_sort(out.begin(), out.end(), [](const GenreTile &a, const GenreTile &b) { return a.count > b.count; });
    if(out.size() > max) out.resize(max);
    std::set<std::string> taken;
    for(auto &tile : out) {
        const EntryRef *any = nullptr, *fresh = nullptr;
        for(const EntryRef *e : all[tile.name]) {
            if((*e)->icon_url.empty()) continue;
            if(!any || Better(**e, **any)) any = e;
            if((!fresh || Better(**e, **fresh)) && !taken.contains((*e)->icon_url)) fresh = e;
        }
        if(const EntryRef *art = fresh ? fresh : any) { tile.art = *art; taken.insert((*art)->icon_url); }
    }
    return out;
}

bool StartsWord(const std::string &hay, const std::string &q) {
    for(auto at = hay.find(q); at != std::string::npos; at = hay.find(q, at + 1)) {
        const auto before = at ? static_cast<unsigned char>(hay[at - 1]) : ' ';
        if(before < 0x80 && !std::isalnum(before)) return true;
    }
    return false;
}

int SearchRank(const Entry &e, const std::string &q) {
    const auto at = e.key.find(q);
    return at == 0 ? 0 : at != std::string::npos ? 1 : StartsWord(e.hay, q) ? 2 : -1;
}

const char *SortKey(SortBy s) {
    switch(s) {
        case SortBy::NameAsc:  return "sort.name_asc";
        case SortBy::NameDesc: return "sort.name_desc";
        case SortBy::Newest:   return "sort.newest";
        case SortBy::Oldest:   return "sort.oldest";
        case SortBy::Largest:  return "sort.largest";
        case SortBy::Smallest: return "sort.smallest";
        case SortBy::BestRated: return "sort.best_rated";
        default:               return "sort.worst_rated";
    }
}

void Grid::DrawScroll(Canvas &c, s32 rows, s32 off) {
    if(rows <= kRows) return;
    const s32 x = Right() + 16, all = Bottom() - kY - 8, h = std::max(48, all * kRows / rows), end = (rows - kRows) * StepY();
    c.RoundRect(x, kY, 6, all, 3, {255, 255, 255, 28});
    c.RoundRect(x, kY + (all - h) * std::min(off, end) / end, 6, h, 3, kText2);
}

// ---- Bar over a grid --------------------------------------------------------------

void GridBar::SetText(const std::string &text) {
    text_   = text;
    folded_ = Fold(text);
}

GridBar::Action GridBar::Type() {
    const auto text = AskText(tr("search.by_name"), text_, 60);
    if(!text || *text == text_) return Action::None;
    SetText(*text);
    return Action::Changed;
}

GridBar::Action GridBar::Use(Part p) {
    if(p == Part::Filters) return Action::Filters;
    if(p == Part::Field) return Type();
    SetText("");
    focus_ = focus_ == Part::Clear ? Part::Field : focus_;  // the button goes away
    return Action::Changed;
}

GridBar::Action GridBar::OnButton(u64 k) {
    if(k & key::A) return Use(focus_);
    if(k & (key::B | key::Down)) Leave();
    else if(k & key::Left) focus_ = focus_ == Part::Filters && !text_.empty() ? Part::Clear : Part::Field;
    else if(k & key::Right) focus_ = focus_ == Part::Field && !text_.empty() ? Part::Clear : Part::Filters;
    return Action::None;
}

GridBar::Action GridBar::OnTap(s32 x, s32 y) {
    if(!text_.empty() && ClearBox().Has(x, y)) return Use(Part::Clear);
    return FieldBox().Has(x, y) ? Use(Part::Field) : FiltersBox().Has(x, y) ? Use(Part::Filters) : Action::None;
}

Hints GridBar::GetHints() const {
    return {{glyph::A, tr(focus_ == Part::Field ? "hints.type" : focus_ == Part::Clear ? "list.clear" : "list.filters")}, {glyph::B, tr("hints.back")}};
}

void GridBar::Draw(Canvas &c, const std::string &filters, bool covered) const {
    const Part on = covered ? Part::None : focus_;
    const Box field = FieldBox(), clear = ClearBox();
    DrawTile(c, field, field.h / 2, on == Part::Field);
    c.DrawIcon(Icon::Search, field.x + 22, field.y + 14, 32, kText2);
    if(!text_.empty()) {
        c.TextFit(field.x + 70, field.y + 9, clear.x - field.x - 86, text_, kBody, kText);
        DrawPill(c, clear, tr("list.clear"), PillStyle::Action, on == Part::Clear);
    }
    DrawPill(c, FiltersBox(), std::string(glyph::X) + "  " + filters, PillStyle::Action, on == Part::Filters);
}

// ---- Panel of filters ---------------------------------------------------------------

void FilterPanel::Show(std::function<std::vector<Page>()> make, std::function<void(s32, s32)> pick, std::function<void(s32)> reset) {
    make_  = std::move(make);
    pick_  = std::move(pick);
    reset_ = std::move(reset);
    pages_ = make_();
    SetPage(0);
}

void FilterPanel::Refresh() {
    if(!Open()) return;
    pages_ = make_();
    const s32 n = static_cast<s32>(pages_[page_].options.size());
    sel_ = std::clamp(sel_, 0, std::max(0, n - 1));
    top_ = std::clamp(top_, std::max(0, sel_ - kRows + 1), sel_);
}

Box FilterPanel::PageBox(s32 i) const {
    const s32 n = static_cast<s32>(pages_.size()), w = (592 - 16 * (n - 1)) / n;
    return {1280 + (w + 16) * i, 128, w, 60};
}

void FilterPanel::SetPage(s32 i) {
    page_ = std::clamp(i, 0, static_cast<s32>(pages_.size()) - 1);
    sel_ = top_ = 0;
    const auto &p = pages_[page_];
    if(p.single) for(std::size_t k = 0; k < p.options.size(); ++k) if(p.options[k].on) sel_ = static_cast<s32>(k);
    top_ = std::max(0, sel_ - kRows + 1);
}

void FilterPanel::Pick(s32 i) {
    if(i < 0 || i >= static_cast<s32>(pages_[page_].options.size())) return;
    sel_ = i;
    pick_(page_, i);
    Refresh();
}

void FilterPanel::Reset() {
    if(pages_[page_].reset.empty()) return;
    reset_(page_);
    Refresh();
}

void FilterPanel::OnButton(u64 k) {
    const s32 n = static_cast<s32>(pages_[page_].options.size());
    if(k & (key::B | key::X)) { Close(); return; }
    if(k & key::A) { Pick(sel_); return; }
    if(k & key::Y) { Reset(); return; }
    if(k & (key::Left | key::Right)) { SetPage(page_ + ((k & key::Right) ? 1 : -1)); return; }
    if((k & key::Up) && sel_ > 0) --sel_;
    if((k & key::Down) && sel_ < n - 1) ++sel_;
    top_ = std::clamp(top_, std::max(0, sel_ - kRows + 1), sel_);
}

void FilterPanel::OnTap(s32 x, s32 y) {
    if(x < kX || kDone.Has(x, y)) { Close(); return; }
    if(kReset.Has(x, y)) { Reset(); return; }
    for(s32 i = 0; i < static_cast<s32>(pages_.size()); ++i) if(PageBox(i).Has(x, y)) { SetPage(i); return; }
    if(y >= kRowY && y < kRowY + kRows * kRowH) Pick(top_ + (y - kRowY) / kRowH);
}

void FilterPanel::OnDrag(s32 dy) {
    const s32 n = static_cast<s32>(pages_[page_].options.size());
    top_ = std::clamp(top_ + dy * 2, 0, std::max(0, n - kRows));
    sel_ = std::clamp(sel_, top_, std::max(top_, std::min(n, top_ + kRows) - 1));
}

void FilterPanel::Draw(Canvas &c) {
    const Canvas::Layer slide(c, c.Enter(), (1 - c.Enter()) * 90);
    c.Shadow(kX, 0, kScreenW - kX + 90, kScreenH, 28, 60, 0.6f);
    c.Glass(kX, -40, kScreenW - kX + 40, kScreenH + 80, 28);
    c.Text(1280, 48, tr("list.filters"), kTitle, kText);
    for(s32 i = 0; i < static_cast<s32>(pages_.size()); ++i) DrawPill(c, PageBox(i), pages_[i].name, i == page_ ? PillStyle::On : PillStyle::Off);

    const Page &p = pages_[page_];
    const s32 n = static_cast<s32>(p.options.size());
    if(n == 0) c.TextWrap(1280, kRowY + 11, 592, 3, p.empty, kBody, kText2);
    for(s32 r = 0; r < kRows && top_ + r < n; ++r) {
        const s32 i = top_ + r, y = kRowY + r * kRowH;
        const Option &o = p.options[i];
        if(i == sel_) { c.RoundRect(1280, y, 592, 64, 14, {255, 255, 255, 26}); c.Focus(1280, y, 592, 64, 14); }
        // A box for what adds up, a ring for a single choice.
        const s32 radius = p.single ? 16 : 8;
        c.RoundRect(1300, y + 16, 32, 32, radius, o.on ? kText : kText3);
        if(o.on) c.DrawIcon(Icon::Check, 1304, y + 20, 24, kOnLight);
        else c.RoundRect(1303, y + 19, 26, 26, radius - 3, kRaised);
        c.TextFit(1352, y + 11, 392, o.label, kBody, kText);
        if(o.count >= 0) c.TextRight(1856, y + 13, std::to_string(o.count), kSmall, kText2);
    }
    if(!p.reset.empty()) DrawButton(c, kReset, p.reset, ButtonStyle::Secondary, false);
    DrawButton(c, kDone, tr("list.done"), ButtonStyle::Primary, false);

    std::string hints = std::string(glyph::A) + " " + tr("hints.select");
    if(!p.reset.empty()) hints += std::string("    ") + glyph::Y + " " + p.reset;
    hints += std::string("    ") + glyph::B + " " + tr("list.done");
    c.TextFit(1280, 1030, 592, hints, kSmall, kText2);
}

SortBy ParseSort(const std::string &key, SortBy otherwise) {
    for(s32 i = 0; i < static_cast<s32>(SortBy::Count); ++i) if(key == SortKey(static_cast<SortBy>(i))) return static_cast<SortBy>(i);
    return otherwise;
}

FilterPanel::Page OrderPage(SortBy now, bool rated) {
    FilterPanel::Page p{tr("list.order"), {}, true};
    const SortBy end = rated ? SortBy::Count : SortBy::BestRated;
    for(s32 i = 0; i < static_cast<s32>(end); ++i) p.options.push_back({tr(SortKey(static_cast<SortBy>(i))), -1, i == static_cast<s32>(now)});
    return p;
}

std::string JoinDot(std::initializer_list<std::string> parts) {
    std::string out;
    for(const auto &p : parts) {
        if(p.empty()) continue;
        if(!out.empty()) out += " \xC2\xB7 ";
        out += p;
    }
    return out;
}

std::string KindName(Source s) { return tr(s == Source::Games ? "kind.game" : s == Source::Ports ? "kind.port" : "kind.homebrew"); }
std::string TabName(Source s) { return tr(std::string("nav.") + SourceKey(s)); }

std::string ErrorText(CatalogStore::Error error, const std::string &detail) {
    const std::string more = detail.empty() ? "" : " (" + detail + ")";
    switch(error) {
        case CatalogStore::Error::Locked:  return tr("state.locked_text");
        case CatalogStore::Error::Thread:  return tr("browse.thread_error");
        case CatalogStore::Error::Invalid: return tr("browse.invalid_index") + detail;
        case CatalogStore::Error::Login:   return tr("state.login_text") + more;
        case CatalogStore::Error::Forbidden: return tr("state.forbidden_text") + more;
        case CatalogStore::Error::NoHost:  return tr("state.nohost_text");
        case CatalogStore::Error::Page:    return tr("state.page_text");
        case CatalogStore::Error::Server:  return tr("state.server_text") + more;
        default:                           return tr("state.network_text") + more;
    }
}

std::string Sentence(std::string s) {
    if(!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

static const char *ProblemKey(pinx::app::Problem p) {
    using P = pinx::app::Problem;
    switch(p) {
        case P::Network: return "network";
        case P::NoHost:  return "nohost";
        case P::Login:   return "login";
        case P::Missing: return "missing";
        case P::Server:  return "server";
        case P::Space:   return "space";
        case P::Storage: return "storage";
        case P::Damaged: return "damaged";
        case P::Format:  return "format";
        case P::Memory:  return "memory";
        case P::System:  return "system";
        default:         return "other";
    }
}

std::string ProblemText(pinx::app::Problem p) { return tr(std::string("problem.") + ProblemKey(p)); }
std::string ProblemHelp(pinx::app::Problem p) { return tr(std::string("problem.") + ProblemKey(p) + "_help"); }

std::string NoticesText(const Transfer &t) {
    using Kind = pinx::install::InstallNotice::Kind;
    std::string out;
    for(const auto &n : t.notices) {
        const std::string text = n.kind == Kind::Firmware ? trf("install_notice.firmware", {n.need, n.have})
                               : tr(n.kind == Kind::NoBase ? "install_notice.nobase" : n.kind == Kind::Older ? "install_notice.older" : "install_notice.tickets");
        out += (out.empty() ? "" : "; ") + text;
    }
    return out;
}

Canvas::Color ToneColor(Said::Tone tone) {
    using Tone = Said::Tone;
    return tone == Tone::Good ? kOk : tone == Tone::Warn ? kWarn : tone == Tone::Bad ? kErr : kText2;
}

Said StatusOf(const Transfer &t) {
    using Stage = Transfer::Stage;
    const bool here = pinx::install::CanInstall(), stalled = t.stalled && t.Moving() && !t.cancel_requested;
    const std::string status = t.cancel_requested ? tr("dl.canceling")
        : t.stage == Stage::Verifying      ? tr("dl.verifying")
        : t.stage == Stage::WaitingInstall ? tr("dl.waiting_install")
        : t.stage == Stage::Unpacking      ? tr("dl.unpacking")
        : t.stage == Stage::Cleaning       ? tr("dl.cleaning")
        : t.install && !here && t.total > 0 && t.done >= t.total ? tr("dl.unpacking")
        : stalled                          ? tr("dl.no_data")
        : t.install || t.stage == Stage::Installing ? trf(here ? "dl.installing_to" : "dl.saving_to", {TargetName(t.to_nand)}) : t.live ? trf("dl.installing_to", {DestinationName(false)})
        : tr("dl.downloading_to");
    const std::string notices = NoticesText(t);
    return {stalled || !notices.empty() ? Said::Tone::Warn : Said::Tone::Plain,
            JoinDot({status, t.parts > 1 ? trf("dl.part", {std::to_string(t.part + 1), std::to_string(t.parts)}) : "", notices})};
}

Said DetailOf(const Transfer &t) {
    const Entry &e = *t.entry;
    if(t.state == Transfer::State::Canceled) return {Said::Tone::Plain, tr("dl.canceled")};
    if(t.state == Transfer::State::Failed)
        return {Said::Tone::Bad, JoinDot({ProblemText(t.problem), t.GoesOn() ? tr("problem.goes_on") : ProblemHelp(t.problem)})};
    if(t.state != Transfer::State::Done) return {Said::Tone::Plain, JoinDot({KindName(e.source), e.size ? pinx::app::HumanSize(e.size) : ""})};
    if(const std::string notices = NoticesText(t); !t.warning.empty() || !notices.empty())
        return {Said::Tone::Warn, trf("dl.done_warning", {notices.empty() ? t.warning : notices})};
    return {Said::Tone::Plain, JoinDot({KindName(e.source), t.Installed() ? trf("dl.installed_to", {t.where.empty() ? TargetName(t.to_nand) : "/" + t.where}) : tr("dl.saved_to")})};
}

std::vector<std::string> StepNames(const Transfer &t) {
    using Step = Transfer::Step;
    const auto name = [&](Step s) {
        switch(s) {
            case Step::Download: return tr("dl.step_download");
            case Step::Extract:  return tr("dl.step_extract");
            case Step::Install:  return tr("dl.step_install");
            case Step::Clean:    return tr("dl.step_clean");
            default: break;
        }
        if(t.live) return tr("dl.step_stream");
        const std::string &f = t.entry->format;
        return tr(!pinx::install::CanInstall() ? "dl.step_convert" : f == "nsz" || f == "xcz" ? "dl.step_stream_packed" : "dl.step_stream");
    };
    const auto steps = t.Steps();
    std::vector<std::string> out;
    for(const Step s : steps) out.push_back(name(s));
    const bool saved = t.state == Transfer::State::Done ? !t.Installed() : steps.size() == 1 && !t.install && !t.live;  // a plain file
    out.push_back(tr(saved ? "dl.step_saved" : "dl.step_installed"));
    return out;
}

std::string PercentText(const Transfer &t) {
    return trf(t.install || t.stage >= Transfer::Stage::Unpacking ? "details.installing" : "details.downloading", {std::to_string(t.Percent())});
}

std::string StepPercent(const Transfer &t) {
    const auto steps = t.Steps();
    const auto now = std::find(steps.begin(), steps.end(), t.Current());
    if(now == steps.end()) return PercentText(t);
    return StepNames(t)[static_cast<std::size_t>(now - steps.begin())] + " " + std::to_string(t.Percent()) + "%";
}

std::string VersionText(const std::string &version) { return version == "0" || version == "v0" ? "" : version; }

std::string BusyText(const CatalogStore &catalog) {
    const auto a = catalog.Now();
    return JoinDot({a.stores > 1 ? trf("status.updating_n", {std::to_string(std::min(a.done + 1, a.total)), std::to_string(a.total)})
                                 : trf(a.opening ? "status.opening" : "status.updating", {a.name}),
                    a.bytes > 0 ? pinx::app::HumanSize(a.bytes) : ""});
}

Said TroubleText(const CatalogStore &catalog) {
    using Error = CatalogStore::Error;
    const auto troubles = catalog.Troubles();
    if(troubles.empty()) return {};
    const auto &[source, part] = troubles.front();
    const bool kept = part->state == CatalogStore::State::Ready;
    const Error error = kept ? part->stale : part->error;
    const std::string why = tr(error == Error::NoHost ? "status.nohost" : error == Error::Login ? "status.login" : error == Error::Forbidden ? "status.forbidden"
                             : error == Error::Invalid ? "status.invalid" : error == Error::Locked ? "status.locked" : error == Error::Page ? "status.page" : error == Error::Server ? "status.server" : "status.network");
    const std::string name = catalog.CatalogName(source, part->catalog);
    std::string text = kept ? trf("status.saved_list", {name, why, FormatDay(part->time)}) : trf("status.failed", {name, why});
    if(troubles.size() > 1) text += " " + trf("status.more", {std::to_string(troubles.size() - 1)});
    return {kept ? Said::Tone::Warn : Said::Tone::Bad, text};
}

std::string BadgeKey(const Services &sv, const Entry &e) {
    if(e.is_directory) return "";
    if(const TransferRef t = sv.queue->Find(e)) {
        if(t->Pending()) return "queued";
        if(t->state == Transfer::State::Done) return t->Installed() ? "installed" : "downloaded";
    }
    const auto here = sv.updates->Of(e);
    return here == UpdateStore::Here::Outdated ? "update" : here == UpdateStore::Here::Installed ? "installed" : "";
}

std::string FormatDate(std::uint64_t d) {
    const unsigned y = static_cast<unsigned>(d / 10000), m = static_cast<unsigned>(d / 100 % 100), day = static_cast<unsigned>(d % 100);
    if(d > 99991231 || y < 1970 || m < 1 || m > 12 || day < 1 || day > 31) return "";
    char ys[16], ms[16], ds[16];
    std::snprintf(ys, sizeof(ys), "%04u", y);
    std::snprintf(ms, sizeof(ms), "%02u", m);
    std::snprintf(ds, sizeof(ds), "%02u", day);
    return trf("format.date", {ys, ms, ds});
}

std::string FormatDay(std::uint64_t seconds) {
    TimeCalendarTime day{};
    TimeCalendarAdditionalInfo more{};
    if(R_FAILED(timeToCalendarTimeWithMyRule(seconds, &day, &more))) return "";
    return FormatDate(day.year * 10000ull + day.month * 100ull + day.day);
}

std::string ResultCode(Result rc) {
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%04d", static_cast<int>(2000 + R_MODULE(rc)), static_cast<int>(R_DESCRIPTION(rc)));
    return text;
}

std::string FormatSpeed(double v) {
    return pinx::app::HumanSize(static_cast<std::uint64_t>(std::max(v, 0.0))) + "/s";
}

std::string FormatTime(double seconds) {
    if(seconds < 0) return "";
    const long s = static_cast<long>(seconds + 0.5);
    if(s < 60) return std::to_string(s) + " s";
    const long m = (s + 30) / 60;
    if(m < 60) return std::to_string(m) + " min";
    return std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min";
}

std::string DestinationName(bool nand) { return tr(nand ? "settings.nand" : "settings.sd_card"); }

std::string TargetName(bool nand) { return pinx::install::CanInstall() ? DestinationName(nand) : tr("settings.games_folder"); }

SpaceInfo ReadSpace(bool nand) {
    SpaceInfo out;
    if(!nand) {
        struct statvfs st{};
        if(statvfs("sdmc:/", &st) == 0 && st.f_blocks > 0) {
            out.free  = static_cast<std::uint64_t>(st.f_bfree) * st.f_frsize;
            out.total = static_cast<std::uint64_t>(st.f_blocks) * st.f_frsize;
            out.ok    = true;
            return out;
        }
    }
    const NcmStorageId id = nand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
    s64 free = 0, total = 0;
    if(R_SUCCEEDED(nsGetFreeSpaceSize(id, &free)) && R_SUCCEEDED(nsGetTotalSpaceSize(id, &total)) && total > 0 && free >= 0) {
        out.free  = static_cast<std::uint64_t>(free);
        out.total = static_cast<std::uint64_t>(total);
        out.ok    = true;
    }
    return out;
}

const BatteryInfo &Battery() {
    static BatteryInfo now;
    static double read_at = -100;
    if(motion::Now() - read_at < 2) return now;
    read_at = motion::Now();
    u32 percent = 0;
    PsmChargerType charger = PsmChargerType_Unconnected;
    now.ok       = R_SUCCEEDED(psmGetBatteryChargePercentage(&percent));
    now.percent  = static_cast<s32>(std::min<u32>(percent, 100));
    now.charging = R_SUCCEEDED(psmGetChargerType(&charger)) && (charger == PsmChargerType_EnoughPower || charger == PsmChargerType_LowPower);
#ifdef PNX_TEST_INPUT
    // "35 1": 35 % and charging.
    if(std::ifstream in(pinx::app::Config::Dir() + "/teste_bateria.txt"); in >> now.percent >> now.charging) now.ok = now.percent >= 0;
#endif
    return now;
}

std::optional<std::string> AskText(const std::string &header, const std::string &initial, u32 max_length, bool secret) {
#ifdef PNX_TEST_INPUT
    return TestInput::Get().NextText();
#endif
    SwkbdConfig kb;
    if(R_FAILED(swkbdCreate(&kb, 0))) return std::nullopt;
    if(secret) swkbdConfigMakePresetPassword(&kb);
    else swkbdConfigMakePresetDefault(&kb);
    swkbdConfigSetHeaderText(&kb, header.c_str());
    swkbdConfigSetInitialText(&kb, initial.c_str());
    swkbdConfigSetStringLenMax(&kb, max_length);
    std::string out(max_length * 4 + 1, '\0');
    const Result rc = swkbdShow(&kb, out.data(), out.size());
    swkbdClose(&kb);
    if(R_FAILED(rc)) return std::nullopt;
    out.resize(std::char_traits<char>::length(out.c_str()));
    if(secret) return out;
    const auto a = out.find_first_not_of(" \t\r\n"), b = out.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : out.substr(a, b - a + 1);
}

}
