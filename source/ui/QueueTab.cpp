#include <ui/QueueTab.hpp>

#include <algorithm>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <install/NcmWrapper.hpp>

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
    const auto before = active_;
    active_ = sv_.queue->Active();
    if(!active_.empty()) ended_ = nullptr;
    else if(!before.empty()) ended_ = before.front()->state == TState::Done ? before.front() : nullptr;
    auto waiting = sv_.queue->Waiting();
    auto failed  = sv_.queue->With({TState::Failed, TState::Canceled});
    auto done    = sv_.queue->With({TState::Done});
    std::reverse(failed.begin(), failed.end());  // the latest first
    std::reverse(done.begin(), done.end());
    counts_[0] = waiting.size();
    counts_[1] = failed.size();
    counts_[2] = done.size();
    counts_[3] = files_.size();
    rows_.clear();
    if(pill_ != kFiles) rows_ = std::move(pill_ == 0 ? waiting : pill_ == 1 ? failed : done);

    follow(active_, card, card_);
    follow(rows_, row, row_);

    const s32 n = Rows();
    row_ = std::clamp(row_, 0, std::max(0, n - 1));
    top_ = std::clamp(top_, 0, std::max(0, n - VisibleRows()));
    if(area_ == Area::Rows) {
        if(n == 0) area_ = Area::Pills;
        else top_ = std::clamp(top_, std::max(0, row_ - VisibleRows() + 1), row_);
    }
    card_ = std::clamp(card_, 0, std::max(0, static_cast<s32>(active_.size()) - 1));
    if((area_ == Area::Card || area_ == Area::Dark) && active_.empty()) area_ = Area::Pills;
}

void QueueTab::OnEnter() {
    dialog_.Close();
    LoadFiles();
    ended_ = nullptr;
    lines_.clear();
    active_.clear();
    rows_.clear();
    hold_ = 0;
    pill_ = 0;
    row_ = top_ = card_ = 0;
    area_ = Area::Card;
    space_wait_ = 0;
    Refresh();
    for(s32 p = 0; p < kPillCount; ++p) if(counts_[p] > 0) { SetPill(p); break; }
}

void QueueTab::Tick() {
    const auto active = active_;
    const auto row    = FocusedRow();
    Refresh();
    // An item ended by itself: a press aimed at it must not hit the next one.
    if(active != active_ || row != FocusedRow()) hold_ = 30;
    else if(hold_ > 0) --hold_;
    // Reading the folder takes time: only when a file came or went.
    if(active != active_) { space_wait_ = 0; LoadFiles(); }
    if(--space_wait_ > 0) return;
    space_wait_ = 300;
    sd_   = ReadSpace(false);
    nand_ = ReadSpace(true);
}

void QueueTab::SetPill(s32 p) {
    pill_ = std::clamp(p, 0, kPillCount - 1);
    rows_.clear();
    row_ = top_ = 0;
    Refresh();
}

void QueueTab::CancelActive(s32 i) {
    if(hold_ > 0 || i >= static_cast<s32>(active_.size()) || active_[i]->cancel_requested) return;
    const TransferRef t = active_[i];
    if(t->install) {  // goes straight into the console: no file
        dialog_.Ask(tr("dl.cancel_title"), t->entry->name, {tr("hints.cancel"), tr("dl.cancel_no")}, [this, t](s32) { sv_.queue->Cancel(t); });
        return;
    }
    dialog_.Ask(tr("dl.cancel_title"), trf("dl.cancel_text", {t->entry->name}),
                {tr("dl.cancel_keep"), tr("dl.cancel_delete"), tr("dl.cancel_no")},
                [this, t](s32 pick) { sv_.queue->Cancel(t, pick == 1); });
}

const SavedFile *QueueTab::FileOfRow() const {
    if(area_ != Area::Rows || row_ >= Rows() || pill_ == 0) return nullptr;
    if(pill_ == kFiles) return &files_[row_];
    const Transfer &t = *rows_[row_];
    const auto it = std::find_if(files_.begin(), files_.end(), [&](const SavedFile &f) { return f.name == t.entry->filename; });
    return t.install || it == files_.end() ? nullptr : &*it;
}

void QueueTab::AskDelete() {
    const SavedFile *f = FileOfRow();
    if(!f || hold_ > 0) return;
    const std::string name = f->name;
    dialog_.Ask(tr("dl.delete_title"),
                trf(f->partial ? "dl.delete_partial" : "dl.delete_complete", {Unescape(name), HumanSize(f->size)}),
                {tr("dl.delete"), tr("hints.cancel")}, [this, name](s32) {
                    sv_.shell->Toast(tr(sv_.queue->DeleteFile(name) ? "dl.deleted" : "dl.delete_failed"));
                    space_wait_ = 0;
                    LoadFiles();
                    Refresh();
                });
}

bool QueueTab::HasOptions() const {
    if(area_ == Area::Rows) return row_ < Rows() && (pill_ <= 1 || FileOfRow());
    return !active_.empty() && !active_[Target()]->cancel_requested;
}

void QueueTab::AskOptions() {
    if(!HasOptions() || hold_ > 0) return;
    if(area_ != Area::Rows) { CancelActive(Target()); return; }
    if(pill_ == 1) { AskFailed(rows_[row_]); return; }
    if(pill_ != 0) { AskDelete(); return; }
    const TransferRef t = rows_[row_];
    std::vector<std::string> labels{tr("dl.dequeue"), tr("hints.cancel")};
    const bool behind = row_ > 0;
    if(behind) labels.insert(labels.begin(), tr("dl.put_first"));
    dialog_.Ask(t->entry->name, tr("dl.waiting"), std::move(labels), [this, t, behind](s32 pick) {
        // It may have started while the question was open.
        if(t->state != TState::Waiting) return;
        if(behind && pick == 0) sv_.queue->PutFirst(t);
        else sv_.queue->Cancel(t);
        Refresh();
    });
}

void QueueTab::AskFailed(const TransferRef &t) {
    std::string text = tr("dl.canceled");
    if(t->state == TState::Failed) {
        text = ProblemText(t->problem) + ". " + ProblemHelp(t->problem);
        if(t->GoesOn()) text += " " + tr("problem.goes_on_help");
        if(!t->error.empty()) text += "\n" + trf("problem.detail", {t->error});
    }
    std::vector<std::string> labels{tr("state.retry"), tr("dl.remove")};
    const bool file = FileOfRow() != nullptr;
    if(file) labels.push_back(tr("dl.delete"));
    labels.push_back(tr("dl.close"));
    dialog_.Ask(t->entry->name, text, std::move(labels), [this, t](s32 pick) {
        if(pick == 0) sv_.queue->Retry(t);
        else if(pick == 1) sv_.queue->Remove(t);
        else if(FocusedRow() == t) AskDelete();
        Refresh();
    });
}

void QueueTab::OnButton(u64 k) {
    if(dialog_.Open()) { dialog_.OnButton(k); return; }
    if(k & key::B) { sv_.shell->GoBack(); return; }
    if(k & key::Y) { AskOptions(); return; }
    const s32 n = Rows(), cards = static_cast<s32>(active_.size());

    if(area_ == Area::Rows) {
        if(k & key::A) { if(pill_ == kFiles) AskDelete(); else sv_.shell->OpenDetails(rows_[row_]->entry); }
        else if(k & key::Up) { if(row_ > 0) --row_; else area_ = Area::Pills; }
        else if((k & key::Down) && row_ < n - 1) ++row_;
        else if(k & key::Left) SetPill(pill_ - 1);
        else if(k & key::Right) SetPill(pill_ + 1);
        else if((k & (key::ZL | key::ZR)) && CanMove()) sv_.queue->Move(rows_[row_], (k & key::ZR) ? 1 : -1);
    } else if(area_ == Area::Dark) {
        if(k & key::A) sv_.shell->TurnScreenOff();
        else if(k & key::Left) area_ = Area::Card;
        else if(k & key::Down) area_ = Area::Pills;
    } else if(area_ == Area::Pills) {
        if((k & key::Up) && cards > 0) { area_ = Area::Card; card_ = cards - 1; }
        else if((k & key::Down) && n > 0) { area_ = Area::Rows; row_ = top_; }
        else if(k & key::Left) SetPill(pill_ - 1);
        else if(k & key::Right) SetPill(pill_ + 1);
    } else {
        if(k & key::A) sv_.shell->OpenDetails(active_[card_]->entry);
        else if((k & key::Up) && card_ > 0) --card_;
        else if(k & key::Right) area_ = Area::Dark;
        else if(k & key::Down) { if(card_ < cards - 1) ++card_; else area_ = Area::Pills; }
    }
    Refresh();
}

void QueueTab::OnTap(s32 x, s32 y) {
    if(dialog_.Open()) { dialog_.OnTap(x, y); return; }
    for(s32 i = 0; i < static_cast<s32>(active_.size()); ++i) {
        if(CancelBox(i).Has(x, y)) { CancelActive(i); return; }
        if(CardBox(i).Has(x, y)) { sv_.shell->OpenDetails(active_[i]->entry); return; }
    }
    if(!active_.empty() && DarkBox().Has(x, y)) { sv_.shell->TurnScreenOff(); return; }
    for(s32 i = 0; i < kPillCount; ++i) if(PillBox(i).Has(x, y)) { SetPill(i); area_ = Area::Pills; return; }
    for(s32 i = 0; i < VisibleRows() && top_ + i < Rows(); ++i) {
        if(!RowBox(i).Has(x, y)) continue;
        row_  = top_ + i;
        area_ = Area::Rows;
        if(pill_ == kFiles) AskDelete();
        else sv_.shell->OpenDetails(rows_[row_]->entry);
        return;
    }
}

void QueueTab::OnDrag(s32, s32 dy) {
    if(dialog_.Open()) return;
    const s32 n = Rows();
    top_ = std::clamp(top_ + 2 * dy, 0, std::max(0, n - VisibleRows()));
    row_ = std::clamp(row_, top_, std::max(top_, std::min(n, top_ + VisibleRows()) - 1));
}

Hints QueueTab::GetHints() const {
    Hints h;
    if(area_ == Area::Rows && pill_ == kFiles) h.push_back({glyph::A, tr("dl.delete")});
    else if(area_ == Area::Dark) h.push_back({glyph::A, tr("dl.screen_off")});
    else if(area_ != Area::Pills) h.push_back({glyph::A, tr("hints.details")});
    if(HasOptions()) h.push_back({glyph::Y, tr("library.options")});
    if(CanMove()) h.push_back({std::string(glyph::ZL) + " " + glyph::ZR, tr("hints.move")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

// One line from the download to the end, and under it the way it goes through.
void QueueTab::DrawLine(Canvas &c, s32 y, const Transfer &t, bool alive) {
    const s32 kX = kTextX, kW = TextRight() - kTextX;
    const bool done = t.state == TState::Done;
    const float at = lines_[t.entry->url].To(static_cast<float>(t.Overall() * kW), done ? 4 : 10);
    c.Bar(kX, y, kW, 12, at / kW, alive && !done);

    using Step = Transfer::Step;
    const bool here = pinx::install::CanInstall();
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
        return tr(!here ? "dl.step_convert" : f == "nsz" || f == "xcz" ? "dl.step_stream_packed" : "dl.step_stream");
    };
    s32 x = kX;
    const std::string arrow = "\xE2\x86\x92";
    for(const Step s : t.Steps()) {
        const bool now = !done && s == t.Current();
        x += c.Text(x, y + 20, name(s), kSmall, now ? kText : kText3) + 14;
        x += c.Text(x, y + 20, arrow, kSmall, kText3) + 14;
    }
    const bool saved = done ? !t.Installed() : t.Steps().size() == 1 && !t.install && !t.live;  // a plain file
    c.Text(x, y + 20, tr(saved ? "dl.step_saved" : "dl.step_installed"), kSmall, done ? kOk : kText3);
}

void QueueTab::DrawCard(Canvas &c, s32 i) {
    const Box b = CardBox(i);
    c.Glass(b.x, b.y, b.w, b.h, 20);
    if(active_.empty() && ended_) {
        const Transfer &t = *ended_;
        DrawCover(c, *sv_.covers, *t.entry, {72, b.y + 24, 192, 192}, 14);
        c.TextFit(288, b.y + 24, TextRight() - kTextX, t.entry->name, kHead, kText);
        c.TextFit(288, b.y + 74, TextRight() - kTextX, t.Installed() ? trf("dl.installed_to", {t.where.empty() ? TargetName(t.to_nand) : "/" + t.where}) : tr("dl.saved_to"), kSmall, kText2);
        DrawLine(c, b.y + 124, t, true);
        c.Text(288, b.y + 188, "100%", kSmall, kText);
        return;
    }
    if(i >= static_cast<s32>(active_.size())) {
        c.Text(72, b.y + 70, tr("dl.idle_title"), kHead, kText);
        c.Text(72, b.y + 128, tr("dl.idle_text"), kSmall, kText2);
        return;
    }
    const Transfer &t = *active_[i];
    const bool on = area_ == Area::Card && card_ == i;
    DrawCover(c, *sv_.covers, *t.entry, {72, b.y + 24, 192, 192}, 14);
    if(on) c.TextSlide(288, b.y + 24, TextRight() - kTextX - 264, t.entry->name, kHead, kText);
    else c.TextFit(288, b.y + 24, TextRight() - kTextX - 264, t.entry->name, kHead, kText);

    using Stage = Transfer::Stage;
    const bool stalled = t.stalled && t.Moving() && !t.cancel_requested;
    const std::string status = t.cancel_requested ? tr("dl.canceling")
        : t.stage == Stage::Verifying      ? tr("dl.verifying")
        : t.stage == Stage::WaitingInstall ? tr("dl.waiting_install")
        : t.stage == Stage::Unpacking      ? tr("dl.unpacking")
        : t.stage == Stage::Cleaning       ? tr("dl.cleaning")
        : t.install && !pinx::install::CanInstall() && t.total > 0 && t.done >= t.total ? tr("dl.unpacking")
        : stalled                          ? tr("dl.no_data")
        : t.install || t.stage == Stage::Installing ? trf(pinx::install::CanInstall() ? "dl.installing_to" : "dl.saving_to", {TargetName(t.to_nand)}) : t.live ? trf("dl.installing_to", {DestinationName(false)})
        : tr("dl.downloading_to");
    const std::string which = t.parts > 1 ? trf("dl.part", {std::to_string(t.part + 1), std::to_string(t.parts)}) : "";
    const std::string notices = NoticesText(t);
    c.TextFit(288, b.y + 74, TextRight() - kTextX - 264, JoinDot({status, which, notices}), kSmall, stalled || !notices.empty() ? kWarn : kText2);

    const Box x = CancelBox(i);
    c.Glass(x.x, x.y, x.w, x.h, 14, on ? 1 : 0.35f);
    if(on) c.Focus(x.x, x.y, x.w, x.h, 14);
    c.TextCenter(x.x, x.y, x.w, x.h, std::string(glyph::Y) + "  " + tr("library.options"), kSmall, t.cancel_requested ? kText3 : kText);

    DrawLine(c, b.y + 124, t, !stalled);
    if(t.total > 0) {
        c.Text(288, b.y + 188, trf("dl.progress", {std::to_string(t.Percent()), HumanSize(t.done), HumanSize(t.total)}), kSmall, kText);
    } else {
        c.Text(288, b.y + 188, HumanSize(t.done), kSmall, kText);
    }
    if(t.speed > 0) c.TextRight(TextRight(), b.y + 188, JoinDot({FormatSpeed(t.speed), FormatTime(t.seconds_left)}), kSmall, kText2);
}

void QueueTab::DrawRow(Canvas &c, const Transfer &t, const Box &b, s32 index) {
    const Entry &e = *t.entry;
    DrawTile(c, b, 16, area_ == Area::Rows && index == row_);
    DrawCover(c, *sv_.covers, e, {60, b.y + 12, 64, 64}, 10);

    std::string detail = JoinDot({KindName(e.source), e.size ? HumanSize(e.size) : ""}), right;
    auto color = kText2;
    if(t.state == TState::Waiting) right = trf("dl.position", {std::to_string(index + 1)});
    else if(t.state == TState::Canceled) { detail = tr("dl.canceled"); right = tr("state.retry"); }
    else if(t.state == TState::Failed) {
        detail = JoinDot({ProblemText(t.problem), t.GoesOn() ? tr("problem.goes_on") : ProblemHelp(t.problem)});
        color  = kErr;
        right  = tr("state.retry");
    } else {
        right = e.size ? HumanSize(e.size) : "";
        if(const std::string notices = NoticesText(t); !t.warning.empty() || !notices.empty()) {
            detail = trf("dl.done_warning", {notices.empty() ? t.warning : notices});
            color  = kWarn;
        }
        else detail = JoinDot({KindName(e.source), t.Installed() ? trf("dl.installed_to", {t.where.empty() ? TargetName(t.to_nand) : "/" + t.where}) : tr("dl.saved_to")});
    }
    const s32 text_w = TextRight() - c.Width(right, kSmall) - 32 - 148;
    c.TextFit(148, b.y + 4, text_w, e.name, kBody, kText);
    c.TextFit(148, b.y + 46, text_w, detail, kSmall, color);
    c.TextRight(TextRight(), b.y + 26, right, kSmall, kText2);
}

void QueueTab::DrawFile(Canvas &c, const SavedFile &f, const Box &b, s32 index) {
    DrawTile(c, b, 16, area_ == Area::Rows && index == row_);
    c.RoundRect(60, b.y + 12, 64, 64, 10, kRaised);
    c.DrawIcon(Icon::Downloads, 76, b.y + 28, 32, kText2);
    const std::string size = HumanSize(f.size);
    const s32 text_w = TextRight() - c.Width(size, kSmall) - 32 - 148;
    c.TextFit(148, b.y + 4, text_w, Unescape(f.name), kBody, kText);
    c.TextFit(148, b.y + 46, text_w, tr(f.partial ? "dl.file_partial" : "dl.file_complete"), kSmall, kText2);
    c.TextRight(TextRight(), b.y + 26, size, kSmall, kText2);
}

void QueueTab::DrawSpace(Canvas &c, s32 y, bool nand) {
    const SpaceInfo &s = nand ? nand_ : sd_;
    const std::string name = DestinationName(nand);
    c.TextFit(SideX(), y, kSideW, nand == (sv_.config->install_to_nand && pinx::install::CanInstall()) ? trf("dl.is_dest", {name}) : name, kSmall, kText);
    if(!s.ok) { c.Text(SideX(), y + 44, tr("dl.unavailable"), kSmall, kText2); return; }
    c.Bar(SideX(), y + 48, kSideW, 8, 1.0 - static_cast<double>(s.free) / static_cast<double>(s.total));
    c.TextFit(SideX(), y + 68, kSideW, trf("dl.space", {HumanSize(s.free), HumanSize(s.total)}), kSmall, kText2);
}

void QueueTab::DrawSide(Canvas &c) {
    const Transfer *t = active_.empty() ? nullptr : active_[Target()].get();
    c.Text(SideX(), 200, tr("dl.activity"), kSmall, kText3);
    c.TextFit(SideX(), 240, kSideW, t ? FormatSpeed(t->speed) : tr("dl.idle"), kHuge, kText);
    const std::string none = "\xE2\x80\x94";
    const std::pair<const char *, std::string> lines[] = {
        {"dl.time_left", t && t->seconds_left >= 0 ? FormatTime(t->seconds_left) : none},
        {"dl.peak",      t && t->peak > 0 ? FormatSpeed(t->peak) : none},
        {"dl.average",   t && t->average > 0 ? FormatSpeed(t->average) : none},
        {"dl.waiting",   std::to_string(counts_[0])}};
    s32 y = 336;
    for(const auto &[label, value] : lines) {
        c.TextFit(SideX(), y, 260, tr(label), kSmall, kText2);
        c.TextRight(Right(), y, value, kSmall, kText);
        y += 44;
    }
    c.Rect(SideX(), 536, kSideW, 2, {255, 255, 255, 32});
    c.Text(SideX(), 560, tr("dl.storage"), kSmall, kText3);
    DrawSpace(c, 612, false);
    DrawSpace(c, 752, true);
    if(!t) return;
    DrawButton(c, DarkBox(), tr("dl.screen_off"), ButtonStyle::Secondary, area_ == Area::Dark);
    c.TextFit(SideX(), 956, kSideW, tr("dl.screen_off_help"), kSmall, kText3);
}

void QueueTab::Draw(Canvas &c) {
    const s32 w = c.Text(48, 116, tr("nav.downloads"), kTitle, kText);
    const std::string active = active_.empty() ? "" : active_.size() == 1 ? tr("dl.active_one")
        : trf("dl.active", {std::to_string(active_.size())});
    const std::string waiting = counts_[0] ? trf("dl.waiting_n", {std::to_string(counts_[0])}) : "";
    c.Text(48 + w + 24, 122, JoinDot({active, waiting}), kHead, kText2);

    for(s32 i = 0; i < Cards(); ++i) DrawCard(c, i);

    static constexpr const char *kPills[] = {"dl.waiting", "dl.failed", "dl.done", "dl.on_card"};
    for(s32 i = 0; i < kPillCount; ++i) {
        const Box b = PillBox(i);
        DrawPill(c, b, tr(kPills[i]) + " (" + std::to_string(counts_[i]) + ")", pill_ == i ? PillStyle::On : PillStyle::Off, area_ == Area::Pills && pill_ == i);
    }

    static constexpr const char *kNone[] = {"dl.none_waiting", "dl.none_failed", "dl.none_done", "dl.none_on_card"};
    if(Rows() == 0) c.Text(48, RowsY() + 16, tr(kNone[pill_]), kSmall, kText2);
    for(s32 i = 0; i < VisibleRows() && top_ + i < Rows(); ++i) {
        if(pill_ == kFiles) DrawFile(c, files_[top_ + i], RowBox(i), top_ + i);
        else DrawRow(c, *rows_[top_ + i], RowBox(i), top_ + i);
    }
    DrawSide(c);
}

}
