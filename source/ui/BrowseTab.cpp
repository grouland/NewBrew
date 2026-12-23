#include <ui/BrowseTab.hpp>

#include <algorithm>
#include <cctype>
#include <map>

#include <app/Format.hpp>
#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;
using State = CatalogStore::State;

std::string BrowseTab::TabName() const { return tr(source_ == Source::Games ? "nav.games" : "nav.ports"); }

const char *BrowseTab::SortKey(Sort s) {
    switch(s) {
        case Sort::NameAsc:  return "sort.name_asc";
        case Sort::NameDesc: return "sort.name_desc";
        case Sort::Newest:   return "sort.newest";
        case Sort::Oldest:   return "sort.oldest";
        case Sort::Largest:  return "sort.largest";
        default:             return "sort.smallest";
    }
}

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
        if(!parents_.empty() && parents_.back().url == url) {
            sel_ = parents_.back().sel;
            top_ = parents_.back().top;
            parents_.pop_back();
        }
        if(sv_.catalog->Path(source_).empty()) parents_.clear();
    }
    // Untouched, the grid stays at the top while the other catalogs arrive.
    Rebuild(same && (sel_ > 0 || top_ > 0));
    if(panel_ == Panel::Filters) BuildOptions();
}

void BrowseTab::Rebuild(bool keep_item) {
    if(view_.empty()) shown_at_ = motion::Now();
    const EntryRef old = keep_item && sel_ < static_cast<s32>(view_.size()) ? view_[sel_] : nullptr;
    const auto &l = sv_.catalog->Current(source_);
    view_ = l.folders;
    files_total_ = static_cast<s32>(l.files.size());

    std::vector<EntryRef> files;
    for(const auto &e : l.files) {
        if(!genres_.empty()) {
            const bool hit = e->genres.empty() ? genres_.count("") > 0
                : std::any_of(e->genres.begin(), e->genres.end(), [&](const std::string &g) { return genres_.count(g) > 0; });
            if(!hit) continue;
        }
        if(!regions_.empty() && !regions_.count(e->region)) continue;
        files.push_back(e);
    }
    files_shown_ = static_cast<s32>(files.size());

    // Items without the sorted field always go last, in name order.
    auto by_value = [](auto field, bool desc) {
        return [field, desc](const EntryRef &a, const EntryRef &b) {
            const auto x = field(*a), y = field(*b);
            if((x == 0) != (y == 0)) return y == 0;
            if(x != y) return desc ? x > y : x < y;
            return a->key < b->key;
        };
    };
    auto date = [](const Entry &e) { return e.release_date; };
    auto size = [](const Entry &e) { return e.size; };
    switch(sort_) {
        case Sort::NameAsc:  std::stable_sort(files.begin(), files.end(), [](auto &a, auto &b) { return a->key < b->key; }); break;
        case Sort::NameDesc: std::stable_sort(files.begin(), files.end(), [](auto &a, auto &b) { return a->key > b->key; }); break;
        case Sort::Newest:   std::stable_sort(files.begin(), files.end(), by_value(date, true)); break;
        case Sort::Oldest:   std::stable_sort(files.begin(), files.end(), by_value(date, false)); break;
        case Sort::Largest:  std::stable_sort(files.begin(), files.end(), by_value(size, true)); break;
        default:             std::stable_sort(files.begin(), files.end(), by_value(size, false)); break;
    }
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
    else if(l.state == State::Ready && files_total_ > 0) ClearFilters();
    else sv_.catalog->Retry(source_);
}

void BrowseTab::ClearFilters() {
    genres_.clear();
    regions_.clear();
    Rebuild(true);
}

void BrowseTab::Activate(s32 i) {
    if(i < 0 || i >= static_cast<s32>(view_.size())) return;
    Select(i);
    const EntryRef e = view_[i];
    if(e->is_directory) {
        parents_.push_back({listing_url_, sel_, top_});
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
    if(panel_ != Panel::None) {
        const s32 n = static_cast<s32>(options_.size());
        if(k & (key::B | (panel_ == Panel::Filters ? key::X : key::Y))) { panel_ = Panel::None; return; }
        if(k & key::A) { SelectOption(panel_sel_); return; }
        if(panel_ == Panel::Filters && (k & key::Y)) { ClearFilters(); return; }
        if(panel_ == Panel::Filters && (k & (key::Left | key::Right))) {
            const bool regions = (k & key::Right) != 0;
            if(regions != panel_regions_) { panel_regions_ = regions; panel_sel_ = panel_top_ = 0; BuildOptions(); }
            return;
        }
        if((k & key::Up) && panel_sel_ > 0) --panel_sel_;
        if((k & key::Down) && panel_sel_ < n - 1) ++panel_sel_;
        panel_top_ = std::clamp(panel_top_, std::max(0, panel_sel_ - kPanelRows + 1), panel_sel_);
        return;
    }

    if(k & key::B) { Back(); return; }
    if(ShowsMessage()) {
        if(k & key::A) MessageAction();
        return;
    }
    if(view_.empty()) return;
    if(k & key::X) { OpenPanel(Panel::Filters); return; }
    if(k & key::Y) { OpenPanel(Panel::Sort); return; }
    if(k & key::A) { Activate(sel_); return; }

    const s32 n = static_cast<s32>(view_.size()), last_row = (n - 1) / kCols, row = sel_ / kCols;
    if((k & key::Left) && sel_ > 0) Select(sel_ - 1);
    else if((k & key::Right) && sel_ < n - 1) Select(sel_ + 1);
    else if((k & key::Up) && row > 0) Select(sel_ - kCols);
    else if((k & key::Down) && row < last_row) Select(std::min(sel_ + kCols, n - 1));
    else if(k & (key::ZL | key::ZR)) {
        const s32 d = (k & key::ZR) ? kRows : -kRows;
        const s32 to = std::clamp(row + d, 0, last_row);
        top_ = std::clamp(top_ + d, 0, std::max(0, last_row - kRows + 1));
        Select(std::min(to * kCols + sel_ % kCols, n - 1));
    }
}

void BrowseTab::OnTap(s32 x, s32 y) {
    if(panel_ != Panel::None) {
        if(x < kPanelX) { panel_ = Panel::None; return; }
        if(panel_ == Panel::Filters) {
            if(kGenrePill.Has(x, y) || kRegionPill.Has(x, y)) {
                panel_regions_ = kRegionPill.Has(x, y);
                panel_sel_ = panel_top_ = 0;
                BuildOptions();
                return;
            }
            if(kClearButton.Has(x, y)) { ClearFilters(); return; }
        }
        if(kDoneButton.Has(x, y)) { panel_ = Panel::None; return; }
        if(y >= kRowY && y < kRowY + kPanelRows * kRowH) {
            const s32 i = panel_top_ + (y - kRowY) / kRowH;
            if(i < static_cast<s32>(options_.size())) { panel_sel_ = i; SelectOption(i); }
        }
        return;
    }
    if(ShowsMessage()) {
        if(kMessageButton.Has(x, y)) MessageAction();
        return;
    }
    if(view_.empty()) return;
    if(kFilterPill.Has(x, y)) { OpenPanel(Panel::Filters); return; }
    if(kSortPill.Has(x, y)) { OpenPanel(Panel::Sort); return; }
    if(x < kMargin || y < kGridY || y >= kFooterY) return;
    const s32 col = (x - kMargin) / kStepX, row = (y - kGridY) / kStepY;
    if(col < kCols && (x - kMargin) % kStepX < kCell) Activate((top_ + row) * kCols + col);
}

void BrowseTab::OnDrag(s32, s32 dy) {
    if(panel_ != Panel::None) {
        const s32 n = static_cast<s32>(options_.size());
        panel_top_ = std::clamp(panel_top_ + dy * 2, 0, std::max(0, n - kPanelRows));
        panel_sel_ = std::clamp(panel_sel_, panel_top_, std::max(panel_top_, std::min(n, panel_top_ + kPanelRows) - 1));
        return;
    }
    if(view_.empty()) return;
    const s32 n = static_cast<s32>(view_.size()), last_row = (n - 1) / kCols;
    top_ = std::clamp(top_ + dy, 0, std::max(0, last_row - kRows + 1));
    const s32 row = std::clamp(sel_ / kCols, top_, top_ + kRows - 1);
    Select(row * kCols + sel_ % kCols);
}

Hints BrowseTab::GetHints() const {
    Hints h;
    if(ShowsMessage()) {
        h = {{glyph::A, tr("hints.select_ok")}};
    } else if(!view_.empty()) {
        h = {{glyph::A, tr("hints.open")}, {glyph::X, tr("list.filters")}, {glyph::Y, tr("hints.sort")},
             {std::string(glyph::ZL) + " " + glyph::ZR, tr("hints.jump")}};
    }
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

void BrowseTab::Draw(Canvas &c) {
    const auto &l = sv_.catalog->Current(source_);
    s32 x = kMargin + c.TextFit(kMargin, 116, 640, TabName() + sv_.catalog->Path(source_), kTitle, kText) + 20;

    if(l.state == State::Loading) {
        c.Text(x, 122, tr("browse.loading"), kHead, kText2);
        for(s32 i = 0; i < kCols * 3; ++i)
            c.Skeleton(kMargin + i % kCols * kStepX, kGridY + i / kCols * kStepY, kCell, kCell, 14);
        return;
    }
    if(ShowsMessage()) {
        if(l.state == State::NoSource)
            DrawMessage(c, trf("state.nosource_title", {TabName()}), tr("state.nosource_text"), tr("state.open_settings"));
        else if(l.state == State::Error)
            DrawMessage(c, tr("state.error_title"), ErrorText(l.error, l.error_text), tr("state.retry"));
        else if(files_total_ > 0)
            DrawMessage(c, tr("state.nomatch_title"), "", tr("state.clear_filters"));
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
    c.TextFit(x, 122, kFilterPill.x - x - 16, count, kHead, kText2);
    const s32 nf = FilterCount();
    DrawPill(c, kFilterPill, std::string(glyph::X) + "  " + (nf ? trf("list.filters_n", {std::to_string(nf)}) : tr("list.filters")));
    DrawPill(c, kSortPill, std::string(glyph::Y) + "  " + trf("list.sort", {tr(SortKey(sort_))}));

    const s32 n = static_cast<s32>(view_.size());
    const s32 off = static_cast<s32>(scroll_.To(static_cast<float>(top_ * kStepY), 24));
    const s32 from = std::max(0, off - 140) / kStepY * kCols, to = std::min(n, ((off + kFooterY - kGridY) / kStepY + 1) * kCols);
    c.Clip(0, 188, kScreenW, kFooterY - 188);
    // The focused one last: it covers its neighbors.
    for(const bool front : {false, true}) for(s32 i = from; i < to; ++i) {
        const Entry &e = *view_[i];
        const s32 cx = kMargin + i % kCols * kStepX, cy = kGridY + i / kCols * kStepY;
        const bool on = i == sel_ && panel_ == Panel::None;
        if(on != front) continue;
        // On arrival the cards come one after the other.
        const Canvas::Layer rise = Rise(c, shown_at_, std::min((i - from) % kCols + (i - from) / kCols * 2, 9));
        const Canvas::Layer scroll(c, 1, 0, static_cast<float>(-off));
        DrawCard(c, *sv_.covers, e, {cx, cy, kCell, kCell}, 14, on);

        if(!e.is_directory) {
            const TransferRef t = sv_.queue->Find(e);
            const std::string badge = !t ? "" : t->Pending() ? tr("badge.queued")
                : t->state == Transfer::State::Done ? tr(t->Installed() ? "badge.installed" : "badge.downloaded") : "";
            if(!badge.empty()) {
                c.RoundRect(cx + 8, cy + 8, c.Width(badge, kSmall) + 24, 40, 20, {13, 13, 15, 205});
                c.Text(cx + 20, cy + 9, badge, kSmall, kText);
            }
        }
        if(on) c.TextSlide(cx, cy + 282, kCell, e.name, kSmall, kText);
        else c.TextFit(cx, cy + 282, kCell, e.name, kSmall, kText);
        std::string first = e.is_directory ? tr("list.folder")
            : source_ == Source::Games ? (e.genres.empty() ? "" : e.genres.front()) : e.ported_from;
        const std::string size = e.size ? pinx::app::HumanSize(e.size) : "";
        if(first.empty() && size.empty())
            for(const char ch : e.format) first += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        // A long genre is cut, never the size.
        if(!first.empty() && !size.empty()) first = c.Fit(first, kSmall, kCell - c.Width(" · " + size, kSmall));
        c.Text(cx, cy + 319, JoinDot({first, size}), kSmall, kText2);
    }
    c.FadeDown(0, kFooterY - 90, kScreenW, 90, kBg);
    c.Unclip();
    // The next row is asked last, so it is ready when the user scrolls.
    for(s32 i = to; i < std::min(n, to + kCols); ++i) sv_.covers->Get(view_[i]->icon_url, CoverStore::Size::Thumb);

    const s32 rows = (n + kCols - 1) / kCols;
    if(rows > kRows) {
        c.RoundRect(1888, kGridY, 6, 800, 3, {255, 255, 255, 28});
        const s32 h = std::max(48, 800 * kRows / rows);
        c.RoundRect(1888, kGridY + (800 - h) * std::min(off, (rows - kRows) * kStepY) / ((rows - kRows) * kStepY), 6, h, 3, kText2);
    }
}

// ---- Side panel ---------------------------------------------------------------

void BrowseTab::OpenPanel(Panel p) {
    panel_ = p;
    panel_sel_ = p == Panel::Sort ? static_cast<s32>(sort_) : 0;
    panel_top_ = 0;
    panel_regions_ = false;
    BuildOptions();
}

void BrowseTab::BuildOptions() {
    options_.clear();
    if(panel_ == Panel::Sort) {
        for(s32 i = 0; i < static_cast<s32>(Sort::Count); ++i) options_.push_back({"", tr(SortKey(static_cast<Sort>(i))), 0});
        return;
    }
    std::map<std::string, s32> counts;
    for(const auto &e : sv_.catalog->Current(source_).files) {
        if(panel_regions_) ++counts[e->region];
        else if(e->genres.empty()) ++counts[""];
        else for(const auto &g : e->genres) ++counts[g];
    }
    const s32 unknown = counts.count("") ? counts[""] : 0;
    counts.erase("");
    if(counts.empty()) return;  // the catalog has no such data
    for(const auto &[value, n] : counts) options_.push_back({value, value, n});
    std::sort(options_.begin(), options_.end(), [](const Option &a, const Option &b) { return Fold(a.label) < Fold(b.label); });
    if(unknown) options_.push_back({"", tr("list.unknown"), unknown});
}

void BrowseTab::SelectOption(s32 i) {
    if(panel_ == Panel::Sort) {
        sort_  = static_cast<Sort>(std::clamp(i, 0, static_cast<s32>(Sort::Count) - 1));
        panel_ = Panel::None;
        sel_ = top_ = 0;
        Rebuild(false);
        return;
    }
    if(i < 0 || i >= static_cast<s32>(options_.size())) return;
    auto &set = panel_regions_ ? regions_ : genres_;
    const std::string &v = options_[i].value;
    if(!set.erase(v)) set.insert(v);
    Rebuild(true);
}

void BrowseTab::DrawOverlay(Canvas &c) {
    const Canvas::Layer slide(c, c.Enter(), (1 - c.Enter()) * 90);
    c.Shadow(kPanelX, 0, kScreenW - kPanelX + 90, kScreenH, 28, 60, 0.6f);
    c.Glass(kPanelX, -40, kScreenW - kPanelX + 40, kScreenH + 80, 28);
    const bool filters = panel_ == Panel::Filters;
    c.Text(1280, 48, tr(filters ? "list.filters" : "list.sort_title"), kTitle, kText);
    if(filters) {
        DrawPill(c, kGenrePill, tr("list.genre"), panel_regions_ ? PillStyle::Off : PillStyle::On);
        DrawPill(c, kRegionPill, tr("list.region"), panel_regions_ ? PillStyle::On : PillStyle::Off);
    }

    const s32 n = static_cast<s32>(options_.size());
    if(n == 0) c.TextWrap(1280, kRowY + 11, 592, 3, tr("list.no_genres"), kBody, kText2);
    for(s32 r = 0; r < kPanelRows && panel_top_ + r < n; ++r) {
        const s32 i = panel_top_ + r, y = kRowY + r * kRowH;
        const Option &o = options_[i];
        if(i == panel_sel_) { c.RoundRect(1280, y, 592, 64, 14, {255, 255, 255, 26}); c.Focus(1280, y, 592, 64, 14); }
        const bool marked = filters ? (panel_regions_ ? regions_ : genres_).count(o.value) > 0 : i == static_cast<s32>(sort_);
        if(marked) c.DrawIcon(Icon::Check, 1296, y + 16, 32, kText);
        c.TextFit(1344, y + 11, 400, o.label, kBody, kText);
        if(filters) c.TextRight(1856, y + 13, std::to_string(o.count), kSmall, kText2);
    }
    if(filters) DrawButton(c, kClearButton, tr("list.clear"), ButtonStyle::Secondary, false);
    DrawButton(c, kDoneButton, tr("list.done"), ButtonStyle::Primary, false);

    std::string hints = std::string(glyph::A) + " " + tr("hints.select");
    if(filters) hints += std::string("    ") + glyph::Y + " " + tr("list.clear");
    hints += std::string("    ") + glyph::B + " " + tr("list.done");
    c.TextFit(1280, 1030, 592, hints, kSmall, kText2);
}

}
