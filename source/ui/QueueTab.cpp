#include <ui/QueueTab.hpp>

#include <algorithm>

#include <app/Format.hpp>
#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::app::HumanSize;
using pinx::i18n::tr;
using pinx::i18n::trf;
using TState = Transfer::State;

void QueueTab::Refresh() {
    // The focus follows the item, not its position.
    const TransferRef card = card_ < static_cast<s32>(active_.size()) ? active_[card_] : nullptr;
    const TransferRef row  = FocusedRow();
    auto follow = [](const std::vector<TransferRef> &list, const TransferRef &t, s32 &index) {
        const auto it = std::find(list.begin(), list.end(), t);
        if(t && it != list.end()) index = static_cast<s32>(it - list.begin());
    };
    active_ = sv_.queue->Active();
    auto waiting = sv_.queue->Waiting();
    auto failed  = sv_.queue->With({TState::Failed, TState::Canceled});
    auto done    = sv_.queue->With({TState::Done});
    std::reverse(failed.begin(), failed.end());  // the latest first
    std::reverse(done.begin(), done.end());
    counts_[0] = waiting.size();
    counts_[1] = failed.size();
    counts_[2] = done.size();
    rows_ = std::move(pill_ == 0 ? waiting : pill_ == 1 ? failed : done);

    follow(active_, card, card_);
    follow(rows_, row, row_);

    const s32 n = static_cast<s32>(rows_.size());
    row_ = std::clamp(row_, 0, std::max(0, n - 1));
    top_ = std::clamp(top_, 0, std::max(0, n - VisibleRows()));
    if(area_ == Area::Rows) {
        if(n == 0) area_ = Area::Pills;
        else top_ = std::clamp(top_, std::max(0, row_ - VisibleRows() + 1), row_);
    }
    card_ = std::clamp(card_, 0, std::max(0, static_cast<s32>(active_.size()) - 1));
    if(area_ == Area::Card && active_.empty()) area_ = Area::Pills;
}

void QueueTab::OnEnter() {
    active_.clear();
    rows_.clear();
    hold_ = 0;
    pill_ = 0;
    row_ = top_ = card_ = 0;
    area_ = Area::Card;
    space_wait_ = 0;
    Refresh();
    for(s32 p = 0; p < 3; ++p) if(counts_[p] > 0) { SetPill(p); break; }
}

void QueueTab::Tick() {
    const auto active = active_;
    const auto row    = FocusedRow();
    Refresh();
    // An item ended by itself: a press aimed at it must not hit the next one.
    if(active != active_ || row != FocusedRow()) hold_ = 30;
    else if(hold_ > 0) --hold_;
    if(--space_wait_ > 0) return;
    space_wait_ = 300;
    sd_   = ReadSpace(false);
    nand_ = ReadSpace(true);
}

void QueueTab::SetPill(s32 p) {
    pill_ = std::clamp(p, 0, 2);
    rows_.clear();
    row_ = top_ = 0;
    Refresh();
}

void QueueTab::CancelActive(s32 i) {
    if(hold_ == 0 && i < static_cast<s32>(active_.size())) sv_.queue->Cancel(active_[i]);
}

void QueueTab::OnButton(u64 k) {
    if(k & key::B) { sv_.shell->GoBack(); return; }
    if(k & key::X) { CancelActive(Target()); return; }
    const s32 n = static_cast<s32>(rows_.size()), cards = static_cast<s32>(active_.size());

    if(area_ == Area::Rows) {
        if(k & key::A) sv_.shell->OpenDetails(rows_[row_]->entry);
        else if((k & key::Y) && pill_ == 0) { if(hold_ == 0) sv_.queue->Cancel(TransferRef(rows_[row_])); }
        else if(k & key::Up) { if(row_ > 0) --row_; else area_ = Area::Pills; }
        else if((k & key::Down) && row_ < n - 1) ++row_;
        else if(k & key::Left) SetPill(pill_ - 1);
        else if(k & key::Right) SetPill(pill_ + 1);
    } else if(area_ == Area::Pills) {
        if((k & key::Up) && cards > 0) { area_ = Area::Card; card_ = cards - 1; }
        else if((k & key::Down) && n > 0) { area_ = Area::Rows; row_ = top_; }
        else if(k & key::Left) SetPill(pill_ - 1);
        else if(k & key::Right) SetPill(pill_ + 1);
    } else {
        if(k & key::A) sv_.shell->OpenDetails(active_[card_]->entry);
        else if((k & key::Up) && card_ > 0) --card_;
        else if(k & key::Down) { if(card_ < cards - 1) ++card_; else area_ = Area::Pills; }
    }
    Refresh();
}

void QueueTab::OnTap(s32 x, s32 y) {
    for(s32 i = 0; i < static_cast<s32>(active_.size()); ++i) {
        if(CancelBox(i).Has(x, y)) { CancelActive(i); return; }
        if(CardBox(i).Has(x, y)) { sv_.shell->OpenDetails(active_[i]->entry); return; }
    }
    for(s32 i = 0; i < 3; ++i) if(PillBox(i).Has(x, y)) { SetPill(i); area_ = Area::Pills; return; }
    for(s32 i = 0; i < VisibleRows() && top_ + i < static_cast<s32>(rows_.size()); ++i) {
        if(!RowBox(i).Has(x, y)) continue;
        row_  = top_ + i;
        area_ = Area::Rows;
        sv_.shell->OpenDetails(rows_[row_]->entry);
        return;
    }
}

void QueueTab::OnDrag(s32, s32 dy) {
    const s32 n = static_cast<s32>(rows_.size());
    top_ = std::clamp(top_ + 2 * dy, 0, std::max(0, n - VisibleRows()));
    row_ = std::clamp(row_, top_, std::max(top_, std::min(n, top_ + VisibleRows()) - 1));
}

Hints QueueTab::GetHints() const {
    Hints h;
    if(!active_.empty() && !active_[Target()]->verifying) h.push_back({glyph::X, tr("hints.cancel")});
    if(area_ != Area::Pills) h.push_back({glyph::A, tr("hints.details")});
    if(area_ == Area::Rows && pill_ == 0) h.push_back({glyph::Y, tr("hints.remove")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

void QueueTab::DrawCard(Canvas &c, s32 i) {
    const Box b = CardBox(i);
    c.RoundRect(b.x, b.y, b.w, b.h, 16, kSurface);
    if(i >= static_cast<s32>(active_.size())) {
        c.Text(72, b.y + 70, tr("dl.idle_title"), kHead, kText);
        c.Text(72, b.y + 128, tr("dl.idle_text"), kSmall, kText2);
        return;
    }
    const Transfer &t = *active_[i];
    const bool on = area_ == Area::Card && card_ == i;
    DrawCover(c, *sv_.covers, *t.entry, {72, b.y + 24, 192, 192}, 12, kSurface);
    if(on) c.TextSlide(288, b.y + 24, 824, t.entry->name, kHead, kText);
    else c.TextFit(288, b.y + 24, 824, t.entry->name, kHead, kText);

    const bool stalled = t.stalled && !t.verifying && !t.cancel_requested;
    const std::string status = t.cancel_requested ? tr("dl.canceling")
        : t.verifying ? tr("dl.verifying")
        : stalled     ? tr("dl.no_data")
        : t.install   ? trf("dl.installing_to", {DestinationName(t.to_nand)}) : tr("dl.downloading_to");
    c.TextFit(288, b.y + 80, 824, status, kSmall, stalled ? kWarn : kText2);

    const Box x = CancelBox(i);
    if(on) c.Focus(x.x, x.y, x.w, x.h, 12, kSurface);
    c.RoundRect(x.x, x.y, x.w, x.h, 12, kRaised);
    c.TextCenter(x.x, x.y, x.w, x.h, std::string(glyph::X) + "  " + tr("hints.cancel"), kSmall, t.cancel_requested || t.verifying ? kText3 : kText);

    if(t.total > 0) {
        c.Bar(288, b.y + 136, 1088, 12, t.Ratio());
        c.Text(288, b.y + 160, trf("dl.progress", {std::to_string(t.Percent()), HumanSize(t.done), HumanSize(t.total)}), kSmall, kText);
    } else {
        c.Text(288, b.y + 160, HumanSize(t.done), kSmall, kText);
    }
    if(t.speed > 0) c.TextRight(1376, b.y + 160, JoinDot({FormatSpeed(t.speed), FormatTime(t.seconds_left)}), kSmall, kText2);
}

void QueueTab::DrawRow(Canvas &c, const Transfer &t, const Box &b, s32 index) {
    const Entry &e = *t.entry;
    if(area_ == Area::Rows && index == row_) c.Focus(b.x, b.y, b.w, b.h, 12, kBg);
    c.RoundRect(b.x, b.y, b.w, b.h, 12, kSurface);
    DrawCover(c, *sv_.covers, e, {60, b.y + 12, 64, 64}, 8, kSurface);

    std::string detail = JoinDot({KindName(e.source), e.size ? HumanSize(e.size) : ""}), right;
    auto color = kText2;
    if(t.state == TState::Waiting) right = trf("dl.position", {std::to_string(index + 1)});
    else if(t.state == TState::Canceled) { detail = tr("dl.canceled"); right = tr("state.retry"); }
    else if(t.state == TState::Failed) {
        detail = t.error.empty() ? tr("dl.no_reason") : trf("dl.failed_with", {t.error});
        color  = kErr;
        right  = tr("state.retry");
    } else {
        right = e.size ? HumanSize(e.size) : "";
        if(!t.warning.empty()) { detail = trf("dl.done_warning", {t.warning}); color = kWarn; }
        else detail = JoinDot({KindName(e.source), t.install ? trf("dl.installed_to", {DestinationName(t.to_nand)}) : tr("dl.saved_to")});
    }
    const s32 text_w = 1376 - c.Width(right, kSmall) - 32 - 148;
    c.TextFit(148, b.y + 4, text_w, e.name, kBody, kText);
    c.TextFit(148, b.y + 46, text_w, detail, kSmall, color);
    c.TextRight(1376, b.y + 26, right, kSmall, kText2);
}

void QueueTab::DrawSpace(Canvas &c, s32 y, bool nand) {
    const SpaceInfo &s = nand ? nand_ : sd_;
    const std::string name = DestinationName(nand);
    c.TextFit(1432, y, 440, nand == sv_.config->install_to_nand ? trf("dl.is_dest", {name}) : name, kSmall, kText);
    if(!s.ok) { c.Text(1432, y + 44, tr("dl.unavailable"), kSmall, kText2); return; }
    c.Bar(1432, y + 48, 440, 8, 1.0 - static_cast<double>(s.free) / static_cast<double>(s.total));
    c.TextFit(1432, y + 68, 440, trf("dl.space", {HumanSize(s.free), HumanSize(s.total)}), kSmall, kText2);
}

void QueueTab::DrawSide(Canvas &c) {
    const Transfer *t = active_.empty() ? nullptr : active_[Target()].get();
    c.Text(1432, 200, tr("dl.activity"), kSmall, kText3);
    c.TextFit(1432, 240, 440, t ? FormatSpeed(t->speed) : tr("dl.idle"), kHuge, kText);
    const std::string none = "\xE2\x80\x94";
    const std::pair<const char *, std::string> lines[] = {
        {"dl.time_left", t && t->seconds_left >= 0 ? FormatTime(t->seconds_left) : none},
        {"dl.peak",      t && t->peak > 0 ? FormatSpeed(t->peak) : none},
        {"dl.average",   t && t->average > 0 ? FormatSpeed(t->average) : none},
        {"dl.waiting",   std::to_string(counts_[0])}};
    s32 y = 336;
    for(const auto &[label, value] : lines) {
        c.TextFit(1432, y, 260, tr(label), kSmall, kText2);
        c.TextRight(kRight, y, value, kSmall, kText);
        y += 44;
    }
    c.Rect(1432, 536, 440, 2, kTrack);
    c.Text(1432, 560, tr("dl.storage"), kSmall, kText3);
    DrawSpace(c, 612, false);
    DrawSpace(c, 752, true);
}

void QueueTab::Draw(Canvas &c) {
    const s32 w = c.Text(48, 116, tr("nav.downloads"), kTitle, kText);
    const std::string active = active_.empty() ? "" : active_.size() == 1 ? tr("dl.active_one")
        : trf("dl.active", {std::to_string(active_.size())});
    const std::string waiting = counts_[0] ? trf("dl.waiting_n", {std::to_string(counts_[0])}) : "";
    c.Text(48 + w + 24, 122, JoinDot({active, waiting}), kHead, kText2);

    for(s32 i = 0; i < Cards(); ++i) DrawCard(c, i);

    static constexpr const char *kPills[] = {"dl.waiting", "dl.failed", "dl.done"};
    for(s32 i = 0; i < 3; ++i) {
        const Box b = PillBox(i);
        if(area_ == Area::Pills && pill_ == i) c.Focus(b.x, b.y, b.w, b.h, b.h / 2, kBg);
        DrawPill(c, b, tr(kPills[i]) + " (" + std::to_string(counts_[i]) + ")", pill_ == i ? kRaised : kSurface,
                 pill_ == i ? kText : kText2, kSmall);
    }

    static constexpr const char *kNone[] = {"dl.none_waiting", "dl.none_failed", "dl.none_done"};
    if(rows_.empty()) c.Text(48, RowsY() + 16, tr(kNone[pill_]), kSmall, kText2);
    for(s32 i = 0; i < VisibleRows() && top_ + i < static_cast<s32>(rows_.size()); ++i)
        DrawRow(c, *rows_[top_ + i], RowBox(i), top_ + i);
    DrawSide(c);
}

}
