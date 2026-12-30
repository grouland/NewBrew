#include <ui/BrowseTab.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>

#include <app/Format.hpp>
#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;
using State = CatalogStore::State;

void BrowseTab::Tick() {
    const std::uint32_t rev = sv_.catalog->Revision(source_);
    if(rev == revision_) return;
    revision_ = rev;
    const std::string &url = sv_.catalog->Current(source_).url;
    const bool same = url == listing_url_;
    listing_url_ = url;
    if(!same) {
        scroll_.last = -1;
        // Entering a folder starts at the top; leaving it goes back to where it was.
        sel_ = top_ = 0;
        touched_ = false;
        if(!parents_.empty() && parents_.back().url == url) {
            sel_ = parents_.back().sel;
            top_ = parents_.back().top;
            bar_.SetText(parents_.back().text);
            parents_.pop_back();
        }
        if(sv_.catalog->Path(source_).empty()) parents_.clear();
    }
    // Untouched, the grid stays at the top while the other catalogs arrive.
    Rebuild(same && (touched_ || sel_ > 0 || top_ > 0));
    panel_.Refresh();
    if(!HasBar()) bar_.Leave();
}

void BrowseTab::Rebuild(bool keep_item) {
    if(view_.empty()) shown_at_ = motion::Now();
    const EntryRef old = keep_item && sel_ < static_cast<s32>(view_.size()) ? view_[sel_] : nullptr;
    const auto &l = sv_.catalog->Current(source_);
    view_.clear();
    for(const auto &f : l.folders) if(bar_.Matches(*f)) view_.push_back(f);
    files_total_ = static_cast<s32>(l.files.size());

    std::vector<EntryRef> files;
    for(const auto &e : l.files) {
        if(!bar_.Matches(*e)) continue;
        if(!genres_.empty()) {
            const bool hit = e->genres.empty() ? genres_.count("") > 0
                : std::any_of(e->genres.begin(), e->genres.end(), [&](const std::string &g) { return genres_.count(g) > 0; });
            if(!hit) continue;
        }
        if(!regions_.empty() && !regions_.count(e->region)) continue;
        if(!bands_.empty() && !bands_.count(BandOf(*e))) continue;
        files.push_back(e);
    }
    files_shown_ = static_cast<s32>(files.size());

    SortGrid(files, sort_, [](const EntryRef &e) -> const Entry & { return *e; }, [](const EntryRef &e) { return e->release_date; });
    view_.insert(view_.end(), files.begin(), files.end());

    if(old) {
        const auto it = std::find_if(view_.begin(), view_.end(), [&](const EntryRef &e) { return SameItem(*e, *old); });
        sel_ = it == view_.end() ? 0 : static_cast<s32>(it - view_.begin());
        if(it == view_.end()) top_ = 0;
    }
    Select(sel_);
}

void BrowseTab::Select(s32 i) {
    const s32 n = static_cast<s32>(view_.size());
    sel_ = std::clamp(i, 0, std::max(0, n - 1));
    const s32 row = sel_ / kCols;
    top_ = std::clamp(top_, std::max(0, row - kRows + 1), row);
}

bool BrowseTab::ShowsMessage() const {
    const auto &l = sv_.catalog->Current(source_);
    return l.state != State::Loading && view_.empty();
}

void BrowseTab::MessageAction() {
    const auto &l = sv_.catalog->Current(source_);
    if(l.state == State::NoSource) sv_.shell->GoTo(Tab::Settings);
    else if(l.state == State::Ready && Narrowed()) ClearAll();
    else sv_.catalog->Retry(source_);
}

void BrowseTab::ClearFilters() {
    genres_.clear();
    regions_.clear();
    bands_.clear();
    Rebuild(true);
}

void BrowseTab::ClearAll() {
    bar_.SetText("");
    ClearFilters();
}

void BrowseTab::OnBar(GridBar::Action a) {
    if(a == GridBar::Action::Filters) OpenPanel();
    if(a != GridBar::Action::Changed) return;
    sel_ = top_ = 0;
    shown_at_ = motion::Now();
    Rebuild(false);
    if(!view_.empty()) bar_.Leave();  // to what was found
}

void BrowseTab::Activate(s32 i) {
    if(i < 0 || i >= static_cast<s32>(view_.size())) return;
    Select(i);
    const EntryRef e = view_[i];
    if(e->is_directory) {
        parents_.push_back({listing_url_, sel_, top_, bar_.Text()});
        bar_.SetText("");  // it was about this list
        sv_.catalog->Open(source_, e);
    } else {
        sv_.shell->OpenDetails(e);
    }
}

void BrowseTab::Back() {
    if(sv_.catalog->Up(source_)) return;
    if(sel_ > 0 || top_ > 0) Select(0);
    else sv_.shell->GoTo(Tab::Discover);
}

void BrowseTab::OnButton(u64 k) {
    if(panel_.Open()) { panel_.OnButton(k); return; }
    if((k & key::X) && HasBar()) { OpenPanel(); return; }
    if(bar_.Focused()) { OnBar(bar_.OnButton(k)); return; }

    if(k & key::B) { Back(); return; }
    touched_ = true;
    if(ShowsMessage()) {
        if((k & key::A) && Failed() && on_other_) sv_.shell->OpenStores(source_);
        else if(k & key::A) MessageAction();
        else if((k & key::Up) && HasBar()) bar_.Enter();
        else if(k & (key::Up | key::Down)) on_other_ = Failed() && (k & key::Down);
        return;
    }
    if(view_.empty()) return;
    if(k & key::A) { Activate(sel_); return; }

    const s32 n = static_cast<s32>(view_.size()), last_row = (n - 1) / kCols, row = sel_ / kCols;
    if((k & key::Left) && sel_ > 0) Select(sel_ - 1);
    else if((k & key::Right) && sel_ < n - 1) Select(sel_ + 1);
    else if(k & key::Up) { if(row > 0) Select(sel_ - kCols); else bar_.Enter(); }
    else if((k & key::Down) && row < last_row) Select(std::min(sel_ + kCols, n - 1));
    else if(k & (key::ZL | key::ZR)) {
        const s32 d = (k & key::ZR) ? kRows : -kRows;
        const s32 to = std::clamp(row + d, 0, last_row);
        top_ = std::clamp(top_ + d, 0, std::max(0, last_row - kRows + 1));
        Select(std::min(to * kCols + sel_ % kCols, n - 1));
    }
}

void BrowseTab::OnTap(s32 x, s32 y) {
    if(panel_.Open()) { panel_.OnTap(x, y); return; }
    if(HasBar()) if(const auto a = bar_.OnTap(x, y); a != GridBar::Action::None) { OnBar(a); return; }
    if(ShowsMessage()) {
        if(MessageButton().Has(x, y)) MessageAction();
        else if(Failed() && OtherButton().Has(x, y)) sv_.shell->OpenStores(source_);
        return;
    }
    if(view_.empty()) return;
    if(x < kMargin || y < kGridY || y >= Bottom()) return;
    const s32 col = (x - kMargin) / Grid::StepX(), row = (y - kGridY) / Grid::StepY();
    if(col < kCols && (x - kMargin) % Grid::StepX() < Grid::Cell()) { bar_.Leave(); Activate((top_ + row) * kCols + col); }
}

void BrowseTab::OnDrag(s32, s32 dy) {
    if(panel_.Open()) { panel_.OnDrag(dy); return; }
    if(view_.empty()) return;
    const s32 n = static_cast<s32>(view_.size()), last_row = (n - 1) / kCols;
    top_ = std::clamp(top_ + dy, 0, std::max(0, last_row - kRows + 1));
    const s32 row = std::clamp(sel_ / kCols, top_, top_ + kRows - 1);
    Select(row * kCols + sel_ % kCols);
}

Hints BrowseTab::GetHints() const {
    if(bar_.Focused()) return bar_.GetHints();
    Hints h;
    if(ShowsMessage()) {
        h = {{glyph::A, tr("hints.select_ok")}};
        if(HasBar()) h.push_back({glyph::X, tr("list.filters")});
    } else if(!view_.empty()) {
        h = {{glyph::A, tr("hints.open")}, {glyph::X, tr("list.filters")}};
        if(static_cast<s32>(view_.size()) > kCols * kRows) h.push_back({std::string(glyph::ZL) + " " + glyph::ZR, tr("hints.jump")});
    }
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

void BrowseTab::Draw(Canvas &c) {
    const auto &l = sv_.catalog->Current(source_);
    s32 x = kMargin + c.TextFit(kMargin, 116, 640, TabName(source_) + sv_.catalog->Path(source_), kTitle, kText) + 20;

    if(l.state == State::Loading) {
        c.Text(x, 122, tr("browse.loading"), kHead, kText2);
        for(s32 i = 0; i < kCols * 3; ++i)
            c.Skeleton(kMargin + i % kCols * Grid::StepX(), kGridY + i / kCols * Grid::StepY(), Grid::Cell(), Grid::Cell(), 14);
        return;
    }
    if(HasBar()) {
        const s32 nf = FilterCount();
        bar_.Draw(c, nf ? trf("list.filters_n", {std::to_string(nf)}) : tr("list.filters"), panel_.Open());
    }
    if(ShowsMessage()) {
        if(l.state == State::NoSource)
            DrawMessage(c, trf("state.nosource_title", {TabName(source_)}), tr("state.nosource_text"), tr("state.open_settings"));
        else if(l.state == State::Error)
            DrawMessage(c, tr("state.error_title"), ErrorText(l.error, l.error_text), tr("state.retry"), true, tr("state.open_settings"), on_other_);
        else if(l.state == State::Ready && Narrowed())
            DrawMessage(c, tr("state.nomatch_title"), "", tr("state.clear_filters"), !bar_.Focused());
        else
            DrawMessage(c, tr("state.empty_title"), l.message.empty() ? tr("state.empty_text") : l.message, tr("state.retry"));
        return;
    }

    std::string count = files_shown_ != files_total_
        ? trf("list.count_filtered", {std::to_string(files_shown_), std::to_string(files_total_)})
        : files_total_ == 1 ? tr("list.count_one") : trf("list.count", {std::to_string(files_total_)});
    if(l.loading > 0) count = JoinDot({count, tr("browse.loading")});
    else if(l.failed > 0)
        count = JoinDot({count, l.failed == 1 ? tr("list.failed_one") : trf("list.failed", {std::to_string(l.failed)})});
    c.TextFit(x, 122, GridBar::FieldBox().x - x - 16, count, kHead, kText2);

    const s32 n = static_cast<s32>(view_.size());
    const s32 off = static_cast<s32>(scroll_.To(static_cast<float>(top_ * Grid::StepY()), 24));
    const s32 from = std::max(0, off - 140) / Grid::StepY() * kCols, to = std::min(n, ((off + Bottom() - kGridY) / Grid::StepY() + 1) * kCols);
    c.Clip(0, 188, kScreenW, Bottom() - 188);
    // The focused one last: it covers its neighbors.
    for(const bool front : {false, true}) for(s32 i = from; i < to; ++i) {
        const Entry &e = *view_[i];
        const s32 cx = kMargin + i % kCols * Grid::StepX(), cy = kGridY + i / kCols * Grid::StepY();
        const bool on = i == sel_ && !panel_.Open() && !bar_.Focused();
        if(on != front) continue;
        // On arrival the cards come one after the other.
        const Canvas::Layer rise = Rise(c, shown_at_, std::min((i - from) % kCols + (i - from) / kCols * 2, 9));
        const Canvas::Layer scroll(c, 1, 0, static_cast<float>(-off));
        DrawCard(c, *sv_.covers, e, {cx, cy, Grid::Cell(), Grid::Cell()}, 14, on);

        if(const std::string badge = BadgeKey(sv_, e); !badge.empty()) DrawBadge(c, cx, cy, tr("badge." + badge), badge == "update");
        DrawScore(c, {cx, cy, Grid::Cell(), Grid::Cell()}, e);
        if(on) c.TextSlide(cx, cy + Grid::Cell() + 8, Grid::Cell(), e.name, kSmall, kText);
        else c.TextFit(cx, cy + Grid::Cell() + 8, Grid::Cell(), e.name, kSmall, kText);
        std::string first = e.is_directory ? tr("list.folder")
            : source_ == Source::Ports ? e.ported_from : e.genres.empty() ? "" : e.genres.front();
        const std::string size = e.size ? pinx::app::HumanSize(e.size, 10) : "";
        if(first.empty() && size.empty())
            for(const char ch : e.format) first += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        // A long genre is cut, never the size.
        if(!first.empty() && !size.empty()) first = c.Fit(first, kSmall, Grid::Cell() - c.Width(" · " + size, kSmall));
        c.Text(cx, cy + Grid::Cell() + 45, JoinDot({first, size}), kSmall, kText2);
    }
    c.FadeDown(0, Bottom() - 90, kScreenW, 90, kBg);
    c.Unclip();
    // The next row is asked last, so it is ready when the user scrolls.
    for(s32 i = to; i < std::min(n, to + kCols); ++i) sv_.covers->Get(view_[i]->icon_url, CoverStore::Size::Thumb);

    Grid::DrawScroll(c, (n + kCols - 1) / kCols, off);
}

// ---- Filters --------------------------------------------------------------------

void BrowseTab::OpenPanel() {
    panel_.Show([this] { return MakePages(); }, [this](s32 page, s32 i) { Pick(page, i); }, [this](s32) { ClearFilters(); });
}

std::vector<FilterPanel::Page> BrowseTab::MakePages() {
    std::vector<FilterPanel::Page> out;
    for(const Page page : {Genres, Regions}) {
        std::map<std::string, s32> counts;
        for(const auto &e : sv_.catalog->Current(source_).files) {
            if(page == Regions) ++counts[e->region];
            else if(e->genres.empty()) ++counts[""];
            else for(const auto &g : e->genres) ++counts[g];
        }
        const s32 unknown = counts.count("") ? counts[""] : 0;
        counts.erase("");
        auto &values = values_[page];
        values.clear();
        for(const auto &[value, n] : counts) values.push_back(value);
        std::sort(values.begin(), values.end(), [](const std::string &a, const std::string &b) { return Fold(a) < Fold(b); });
        if(!values.empty() && unknown) values.push_back("");  // without any, the catalog has no such data

        FilterPanel::Page p{tr(page == Genres ? "list.genre" : "list.region"), {}, false, tr("list.no_genres"), tr("list.clear")};
        const auto &marked = page == Genres ? genres_ : regions_;
        for(const auto &v : values) p.options.push_back({v.empty() ? tr("list.unknown") : v, v.empty() ? unknown : counts[v], marked.count(v) > 0});
        out.push_back(std::move(p));
    }
    if(Rated()) {
        std::array<s32, kBands> counts{};
        for(const auto &e : sv_.catalog->Current(source_).files) ++counts[static_cast<std::size_t>(BandOf(*e))];
        FilterPanel::Page p{tr("list.score"), {}, false, tr("list.no_genres"), tr("list.clear")};
        const bool any = std::any_of(counts.begin(), counts.end() - 1, [](s32 n) { return n > 0; });
        const char *const names[kBands] = {"list.score_90", "list.score_75", "list.score_50", "list.score_low", "list.score_none"};
        for(s32 i = 0; any && i < kBands; ++i) p.options.push_back({tr(names[i]), counts[static_cast<std::size_t>(i)], bands_.count(i) > 0});
        out.push_back(std::move(p));
    }
    out.push_back(OrderPage(sort_, Rated()));
    return out;
}

void BrowseTab::Pick(s32 index, s32 i) {
    const Page page = PageAt(index);
    if(page == Order) {
        sort_ = static_cast<SortBy>(i);
        sel_ = top_ = 0;
        Rebuild(false);
        return;
    }
    if(page == Scores) {
        if(!bands_.erase(i)) bands_.insert(i);
        Rebuild(true);
        return;
    }
    if(i >= static_cast<s32>(values_[page].size())) return;
    auto &set = page == Regions ? regions_ : genres_;
    const std::string &v = values_[page][i];
    if(!set.erase(v)) set.insert(v);
    Rebuild(true);
}

}
