#include <ui/LibraryTab.hpp>

#include <algorithm>
#include <cstdio>

#include <app/Format.hpp>
#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::app::HumanSize;
using pinx::i18n::tr;
using pinx::i18n::trf;
using State = LibraryStore::State;

void LibraryTab::OnEnter() {
    dialog_.Close();
    shown_at_ = motion::Now();
    sv_.library->Reload();
}

void LibraryTab::Tick() {
    if(sv_.library->Revision() != revision_) {
        const bool first = view_.empty();
        Rebuild();
        if(first) shown_at_ = motion::Now();
    }
    const auto done = sv_.queue->With({Transfer::State::Done}).size();
    if(done != installed_) {
        installed_ = done;
        sv_.library->Reload();
    }
}

void LibraryTab::Rebuild() {
    const std::uint64_t old = view_.empty() ? 0 : view_[sel_].entry->title_id;
    revision_ = sv_.library->Revision();
    view_     = sv_.library->Titles();
    total_    = 0;
    for(const auto &t : view_) total_ += t.entry->size;
    std::sort(view_.begin(), view_.end(), [this](const Title &a, const Title &b) {
        if(by_size_ && a.entry->size != b.entry->size) return a.entry->size > b.entry->size;
        return a.entry->key < b.entry->key;
    });
    const auto it = std::find_if(view_.begin(), view_.end(), [&](const Title &t) { return t.entry->title_id == old; });
    // Removed: the focus stays in the same place.
    Select(it == view_.end() ? sel_ : static_cast<s32>(it - view_.begin()));
}

void LibraryTab::Sort() {
    by_size_ = !by_size_;
    Rebuild();
    top_ = 0;
    Select(0);
    shown_at_ = motion::Now();
}

void LibraryTab::Select(s32 i) {
    const s32 n = static_cast<s32>(view_.size());
    sel_ = std::clamp(i, 0, std::max(0, n - 1));
    const s32 row = sel_ / kCols;
    top_ = std::clamp(top_, std::max(0, row - kRows + 1), row);
}

void LibraryTab::Play() {
    const EntryRef e = view_[sel_].entry;
    if(sv_.library->Removing()) { sv_.shell->Toast(tr("library.wait")); return; }
    if(sv_.queue->Installing(e->title_id)) { sv_.shell->Toast(tr("library.installing")); return; }
    sv_.shell->Launch(e);
}

void LibraryTab::ShowOptions() {
    const Title t = view_[sel_];
    dialog_.Ask(t.entry->name, JoinDot({t.entry->publisher, t.entry->version, t.entry->size ? HumanSize(t.entry->size) : ""}),
                {tr("library.play"), tr("library.remove"), tr("hints.cancel")}, [this, id = t.entry->title_id](s32 i) {
                    // The list may have changed while the panel was open.
                    const auto it = std::find_if(view_.begin(), view_.end(), [id](const Title &o) { return o.entry->title_id == id; });
                    if(it == view_.end()) return;
                    Select(static_cast<s32>(it - view_.begin()));
                    if(i == 0) Play(); else AskRemove();
                });
}

void LibraryTab::AskRemove() {
    const Title t = view_[sel_];
    const std::string name = t.entry->name;
    if(sv_.library->Removing()) { sv_.shell->Toast(tr("library.wait")); return; }
    if(LibraryStore::IsRunning(*t.entry)) { sv_.shell->Toast(tr("library.running")); return; }
    if(sv_.queue->Installing(t.entry->title_id)) { sv_.shell->Toast(tr("library.installing")); return; }
    const std::string where = JoinDot({t.sd ? trf("library.in", {HumanSize(t.sd), DestinationName(false)}) : "",
                                       t.nand ? trf("library.in", {HumanSize(t.nand), DestinationName(true)}) : ""});
    dialog_.Ask(trf("library.remove_title", {name}), (where.empty() ? "" : where + ". ") + tr("library.remove_text"),
                {tr("library.remove"), tr("hints.cancel")}, [this, e = t.entry](s32) {
                    // An installation may have started while the question was open.
                    if(sv_.queue->Installing(e->title_id)) { sv_.shell->Toast(tr("library.installing")); return; }
                    sv_.queue->SetHold(true);
                    sv_.library->Remove(e);
                });
}

// ---- Input ----------------------------------------------------------------------

void LibraryTab::OnButton(u64 k) {
    if(dialog_.Open()) { dialog_.OnButton(k); return; }
    if(k & key::B) {
        if(sel_ > 0) Select(0);
        else sv_.shell->GoTo(Tab::Discover);
        return;
    }
    if(ShowsMessage()) {
        if(k & key::A) sv_.library->Reload();
        return;
    }
    if(view_.empty()) return;
    if(k & key::A) { Play(); return; }
    if(k & key::X) { ShowOptions(); return; }
    if(k & key::Y) { Sort(); return; }

    const s32 n = static_cast<s32>(view_.size()), last_row = (n - 1) / kCols, row = sel_ / kCols;
    if((k & key::Left) && sel_ > 0) Select(sel_ - 1);
    else if((k & key::Right) && sel_ < n - 1) Select(sel_ + 1);
    else if((k & key::Up) && row > 0) Select(sel_ - kCols);
    else if((k & key::Down) && row < last_row) Select(std::min(sel_ + kCols, n - 1));
    else if(k & (key::ZL | key::ZR)) {
        const s32 d = (k & key::ZR) ? kRows : -kRows;
        top_ = std::clamp(top_ + d, 0, std::max(0, last_row - kRows + 1));
        Select(std::min(std::clamp(row + d, 0, last_row) * kCols + sel_ % kCols, n - 1));
    }
}

void LibraryTab::OnTap(s32 x, s32 y) {
    if(dialog_.Open()) { dialog_.OnTap(x, y); return; }
    if(ShowsMessage()) {
        if(kMessageButton.Has(x, y)) sv_.library->Reload();
        return;
    }
    if(view_.empty()) return;
    if(kSortPill.Has(x, y)) { Sort(); return; }
    if(x < kMargin || y < kGridY || y >= kFooterY) return;
    const s32 col = (x - kMargin) / kStepX, i = (top_ + (y - kGridY) / kStepY) * kCols + col;
    if(col >= kCols || (x - kMargin) % kStepX >= kCell || i >= static_cast<s32>(view_.size())) return;
    Select(i);
    ShowOptions();  // a stray touch must not close the app
}

void LibraryTab::OnDrag(s32, s32 dy) {
    if(dialog_.Open() || view_.empty()) return;
    const s32 last_row = (static_cast<s32>(view_.size()) - 1) / kCols;
    top_ = std::clamp(top_ + dy, 0, std::max(0, last_row - kRows + 1));
    Select(std::clamp(sel_ / kCols, top_, top_ + kRows - 1) * kCols + sel_ % kCols);
}

Hints LibraryTab::GetHints() const {
    Hints h;
    if(ShowsMessage()) h.push_back({glyph::A, tr("hints.select_ok")});
    else if(!view_.empty())
        h = {{glyph::A, tr("library.play")}, {glyph::X, tr("library.options")}, {glyph::Y, tr("hints.sort")}, {std::string(glyph::ZL) + " " + glyph::ZR, tr("hints.jump")}};
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

// ---- Drawing --------------------------------------------------------------------

void LibraryTab::Draw(Canvas &c) {
    const s32 x = kMargin + c.Text(kMargin, 116, tr("nav.library"), kTitle, kText) + 20;
    if(ShowsMessage()) {
        if(sv_.library->GetState() == State::Error) {
            char code[32];
            const Result rc = sv_.library->Error();
            std::snprintf(code, sizeof(code), "%04d-%04d", static_cast<int>(2000 + R_MODULE(rc)), static_cast<int>(R_DESCRIPTION(rc)));
            DrawMessage(c, tr("library.error_title"), trf("library.error_text", {code}), tr("state.retry"));
        } else {
            DrawMessage(c, tr("library.empty_title"), tr("library.empty_text"), tr("library.refresh"));
        }
        return;
    }
    if(view_.empty()) {
        c.Text(x, 122, tr("browse.loading"), kHead, kText2);
        for(s32 i = 0; i < kCols * 3; ++i)
            c.Skeleton(kMargin + i % kCols * kStepX, kGridY + i / kCols * kStepY, kCell, kCell, 14);
        return;
    }

    const s32 n = static_cast<s32>(view_.size());
    c.TextFit(x, 122, kSortPill.x - x - 16, JoinDot({n == 1 ? tr("library.count_one") : trf("library.count", {std::to_string(n)}), HumanSize(total_)}), kHead, kText2);
    DrawPill(c, kSortPill, std::string(glyph::Y) + "  " + trf("list.sort", {tr(by_size_ ? "sort.largest" : "sort.name_asc")}));

    const s32 off = static_cast<s32>(scroll_.To(static_cast<float>(top_ * kStepY), 24));
    const s32 from = std::max(0, off - 140) / kStepY * kCols, to = std::min(n, ((off + kFooterY - kGridY) / kStepY + 1) * kCols);
    c.Clip(0, 188, kScreenW, kFooterY - 188);
    // The focused one last: it covers its neighbors.
    for(const bool front : {false, true}) for(s32 i = from; i < to; ++i) {
        const Entry &e = *view_[i].entry;
        const s32 cx = kMargin + i % kCols * kStepX, cy = kGridY + i / kCols * kStepY;
        const bool on = i == sel_ && !dialog_.Open();
        if(on != front) continue;
        const bool leaving = sv_.library->Removing() && sv_.library->Removing()->title_id == e.title_id;
        const Canvas::Layer rise = Rise(c, shown_at_, std::min((i - from) % kCols + (i - from) / kCols * 2, 9));
        const Canvas::Layer scroll(c, leaving ? 0.45f : 1, 0, static_cast<float>(-off));
        DrawCard(c, *sv_.covers, e, {cx, cy, kCell, kCell}, 14, on);
        if(on) c.TextSlide(cx, cy + 282, kCell, e.name, kSmall, kText);
        else c.TextFit(cx, cy + 282, kCell, e.name, kSmall, kText);
        c.TextFit(cx, cy + 319, kCell, leaving ? tr("library.removing") : JoinDot({e.size ? HumanSize(e.size) : "", e.version}), kSmall, kText2);
    }
    c.FadeDown(0, kFooterY - 90, kScreenW, 90, kBg);
    c.Unclip();
    for(s32 i = to; i < std::min(n, to + kCols); ++i) sv_.covers->Get(view_[i].entry->icon_url, CoverStore::Size::Thumb);

    const s32 rows = (n + kCols - 1) / kCols;
    if(rows > kRows) {
        c.RoundRect(1888, kGridY, 6, 800, 3, {255, 255, 255, 28});
        const s32 h = std::max(48, 800 * kRows / rows);
        c.RoundRect(1888, kGridY + (800 - h) * std::min(off, (rows - kRows) * kStepY) / ((rows - kRows) * kStepY), 6, h, 3, kText2);
    }
}

}
