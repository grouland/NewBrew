#include <ui/SearchTab.hpp>

#include <algorithm>
#include <cctype>

#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

void SearchTab::Tick() {
    auto now = revisions_;
    for(const Source s : kSources) now[static_cast<std::size_t>(s)] = sv_.catalog->Revision(s);
    if(now == revisions_) return;
    revisions_ = now;

    SourceLists lists{};
    for(const Source s : kSources) lists[static_cast<std::size_t>(s)] = &sv_.catalog->AllFiles(s);
    genres_ = TopGenres(lists, kMaxGenres);
    if(mode_ == Mode::Start) focus_ = std::min(focus_, static_cast<s32>(genres_.size()) - 1);
    else Run();
}

void SearchTab::Type() {
    const auto text = AskText(tr("search.placeholder"), mode_ == Mode::Text ? query_ : "", 60);
    if(!text) return;
    if(text->empty()) Clear();
    else Show(Mode::Text, *text);
}

void SearchTab::Show(Mode mode, const std::string &query) {
    mode_  = mode;
    query_ = query;
    for(auto &r : rails_) r.sel = r.first = 0;
    Run();
    focus_ = NextRail(-1, 1);
    sv_.catalog->ScanFolders();
}

void SearchTab::Run() {
    const std::string q = Fold(query_);
    for(s32 i = 0; i < kSourceCount; ++i) {
        Rail &r = rails_[i];
        std::vector<std::pair<int, EntryRef>> found;
        for(const auto &e : sv_.catalog->AllFiles(static_cast<Source>(i))) {
            int rank = -1;
            if(mode_ == Mode::Genre) {
                if(std::find(e->genres.begin(), e->genres.end(), query_) != e->genres.end()) rank = 0;
            } else rank = SearchRank(*e, q);
            if(rank >= 0) found.push_back({rank, e});
        }
        std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
            return a.first != b.first ? a.first < b.first : a.second->key < b.second->key;
        });
        r.title = TabName(static_cast<Source>(i));
        // Folders keep arriving: the focus stays on the same item.
        const EntryRef old = r.sel > 0 && r.sel < static_cast<s32>(r.items.size()) ? r.items[r.sel] : nullptr;
        r.items.clear();
        for(auto &f : found) r.items.push_back(std::move(f.second));
        if(old) {
            const auto at = std::find_if(r.items.begin(), r.items.end(), [&](const EntryRef &e) { return SameItem(*e, *old); });
            if(at != r.items.end()) r.Move(static_cast<s32>(at - r.items.begin()) - r.sel);
        }
        if(r.sel >= static_cast<s32>(r.items.size())) r.sel = r.first = 0;
    }
    if(focus_ >= 0 && (focus_ >= kSourceCount || rails_[focus_].items.empty())) focus_ = NextRail(-1, 1);
}

s32 SearchTab::NextRail(s32 from, s32 d) const {
    for(s32 i = from + d; i >= 0 && i < kSourceCount; i += d) if(!rails_[i].items.empty()) return i;
    return d > 0 ? from : -1;
}

void SearchTab::OnButton(u64 k) {
    if(k & key::B) {
        if(focus_ >= 0) focus_ = kOnField;
        else if(mode_ != Mode::Start) Clear();
        else sv_.shell->GoTo(Tab::Discover);
        return;
    }
    if(focus_ < 0) {
        if(k & key::A) { if(focus_ == kOnClear) Clear(); else Type(); }
        else if(k & key::Right) focus_ = mode_ == Mode::Start ? kOnField : kOnClear;
        else if(k & key::Left) focus_ = kOnField;
        else if(k & key::Down) {
            if(mode_ != Mode::Start) focus_ = NextRail(-1, 1);
            else if(!genres_.empty()) focus_ = 0;
        }
        return;
    }
    if(mode_ == Mode::Start) {
        const s32 n = static_cast<s32>(genres_.size());
        if(k & key::A) Show(Mode::Genre, std::string(genres_[focus_].name));
        else if((k & key::Left) && focus_ > 0) --focus_;
        else if((k & key::Right) && focus_ < n - 1) ++focus_;
        else if(k & key::Up) focus_ = focus_ < kCols ? -1 : focus_ - kCols;
        else if((k & key::Down) && focus_ / kCols < (n - 1) / kCols) focus_ = std::min(focus_ + kCols, n - 1);
        return;
    }
    Rail &r = rails_[focus_];
    if(k & key::A) sv_.shell->OpenDetails(r.items[r.sel]);
    else if(k & key::Left) r.Move(-1);
    else if(k & key::Right) r.Move(1);
    else if(k & key::Up) focus_ = NextRail(focus_, -1);
    else if(k & key::Down) focus_ = NextRail(focus_, 1);
}

void SearchTab::OnTap(s32 x, s32 y) {
    if(FieldBox().Has(x, y)) {
        focus_ = kOnField;
        if(mode_ != Mode::Start && ClearBox().Has(x, y)) Clear();
        else Type();
        return;
    }
    if(mode_ == Mode::Start) {
        for(s32 i = 0; i < static_cast<s32>(genres_.size()); ++i)
            if(GenreBox(i).Has(x, y)) { Show(Mode::Genre, std::string(genres_[i].name)); return; }
        return;
    }
    if(Nothing()) { if(MessageButton().Has(x, y)) Type(); return; }
    if(y >= Bottom()) return;
    const s32 first = FirstRail();
    for(s32 i = first; i < kSourceCount; ++i)
        if(const EntryRef e = rails_[i].Hit(kRailY + kRailStep * (i - first), x, y)) { focus_ = i; sv_.shell->OpenDetails(e); return; }
}

void SearchTab::OnDrag(s32 dx, s32 dy) {
    if(mode_ != Mode::Start && dy != 0) { focus_ = NextRail(std::max(focus_, kOnField), dy > 0 ? 1 : -1); return; }
    if(mode_ != Mode::Start && dx != 0) rails_[focus_ >= 0 ? focus_ : std::max(0, NextRail(-1, 1))].Scroll(dx);
}

Hints SearchTab::GetHints() const {
    Hints h;
    h.push_back({glyph::A, tr(focus_ == kOnField ? "hints.type" : focus_ == kOnClear ? "list.clear" : "hints.open")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

// The cover that stands for the genre and, out of focus and dark, behind the name too.
void SearchTab::DrawGenre(Canvas &c, const GenreTile &g, const Box &b, bool focused) {
    const std::uint64_t id = 0x7300000000000000ULL ^ (static_cast<std::uint64_t>(b.x) << 32) ^ static_cast<std::uint64_t>(b.y);
    const float hot = c.Hot(id, focused);
    c.Glass(b.x, b.y, b.w, b.h, 16, hot);
    s32 right = b.x + b.w - 24;
    if(g.art) {
        const std::string &url = g.art->icon_url;
        if(SDL_Texture *blur = BlurOf(*sv_.covers, url)) {
            const float in = sv_.covers->Fade(url, CoverStore::Size::Blur);
            c.Image(blur, b.x, b.y, b.w, b.h, 16, in);
            c.RoundRect(b.x, b.y, b.w, b.h, 16, {0, 0, 0, static_cast<u8>(motion::Lerp(153, 128, hot) * in)});
        }
        DrawCover(c, *sv_.covers, *g.art, {b.x + b.w - 95, b.y + 1, 94, 94}, 15);
        right -= 91;
    }
    right -= c.TextRight(right, b.y + 29, std::to_string(g.count), kSmall, g.art ? kText : kText2) + 16;
    c.TextFit(b.x + 24, b.y + 27, right - b.x - 24, g.name, kBody, kText);
    if(!focused) return;
    c.Glare(b.x, b.y, b.w, b.h, 16, c.HotAge(id));
    c.Focus(b.x, b.y, b.w, b.h, 16);
}

void SearchTab::Draw(Canvas &c) {
    DrawTile(c, FieldBox(), 40, focus_ == kOnField && !Nothing());
    c.DrawIcon(Icon::Search, 80, 144, 32, kText2);
    const std::string text = mode_ == Mode::Start ? tr("search.placeholder")
                           : mode_ == Mode::Genre ? trf("search.genre", {query_}) : query_;
    c.TextFit(128, 135, Right() - 432, text, kHead, mode_ == Mode::Start ? kText2 : kText);
    if(mode_ == Mode::Start) c.TextRight(Right() - 32, 142, std::string(glyph::A) + " " + tr("hints.type"), kSmall, kText2);
    else DrawPill(c, ClearBox(), tr("list.clear"), PillStyle::Action, focus_ == kOnClear);

    if(mode_ == Mode::Start) {
        if(genres_.empty()) { c.Text(48, 300, tr("search.start"), kBody, kText2); return; }
        c.Text(48, 232, tr("search.by_genre"), kHead, kText);
        for(s32 i = 0; i < static_cast<s32>(genres_.size()); ++i) DrawGenre(c, genres_[i], GenreBox(i), i == focus_);
        return;
    }
    const std::size_t left = sv_.catalog->ScanLeft();
    const std::string note = left > 0 ? trf("search.scanning", {std::to_string(left)}) : sv_.catalog->HasUnopenedFolders() ? tr("search.folders") : "";
    if(Nothing()) {
        DrawMessage(c, trf(left > 0 ? "search.none_yet" : "search.none_title", {query_}), note, tr("search.again"), focus_ == kOnField);
        return;
    }
    const s32 y0 = kRailY - static_cast<s32>(scroll_.To(static_cast<float>(kRailStep * FirstRail()), 14));
    c.Clip(0, 212, kScreenW, Bottom() - 212);
    for(s32 i = 0; i < kSourceCount; ++i) {
        const s32 y = y0 + kRailStep * i;
        if(y > -kRailStep && y < Bottom()) rails_[i].Draw(c, *sv_.covers, y, focus_ == i, tr("search.none_here"));
    }
    c.Unclip();
    // Beside the title of the first row, which is always short.
    if(!note.empty()) c.TextRight(Right(), kRailY + 3, c.Fit(note, kSmall, Right() - 672), kSmall, kText2);
}

}
