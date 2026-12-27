#include <ui/UpdatePanel.hpp>

#include <algorithm>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <install/NcmWrapper.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::app::HumanSize;
using pinx::i18n::tr;
using pinx::i18n::trf;

namespace {

constexpr const char *kArrow = "  \xE2\x86\x92  ";

bool Pending(const TransferRef &t) { return t && t->Pending(); }

}

std::string UpdatePanel::Situation(const Services &sv, const UpdateStore::Update &u) {
    const TransferRef t = sv.queue->Find(u.item->url);
    if(!t) return "";
    if(t->state == Transfer::State::Waiting) return tr("badge.queued");
    if(t->state == Transfer::State::Active)
        return trf(t->install || t->stage >= Transfer::Stage::Unpacking ? "details.installing" : "details.downloading", {std::to_string(t->Percent())});
    return t->state == Transfer::State::Failed ? ProblemText(t->problem) : "";
}

void UpdatePanel::Show() {
    open_  = true;
    focus_ = OnAll;
    top_   = 0;
    hold_  = 0;
    revision_ = sv_.updates->Revision();
    Select(0);
}

void UpdatePanel::Select(s32 i) {
    sel_ = std::clamp(i, 0, std::max(0, Count() - 1));
    top_ = std::clamp(top_, std::max(0, sel_ - kRows + 1), std::min(sel_, std::max(0, Count() - kRows)));
    at_  = Count() > 0 ? sv_.updates->All()[static_cast<std::size_t>(sel_)].key : "";
}

void UpdatePanel::Tick() {
    if(hold_ > 0) --hold_;
    if(!open_ || revision_ == sv_.updates->Revision()) return;
    revision_ = sv_.updates->Revision();
    if(Count() == 0) { open_ = false; return; }
    // One is done and left: the focus stays with its item, or in its place.
    const auto &all = sv_.updates->All();
    const auto it = std::find_if(all.begin(), all.end(), [this](const auto &u) { return u.key == at_; });
    if(it == all.end() && focus_ == OnRows) hold_ = 30;
    Select(it == all.end() ? sel_ : static_cast<s32>(it - all.begin()));
}

void UpdatePanel::StartAll() {
    if(sv_.updates->Left() == 0) { sv_.shell->GoTo(Tab::Downloads); return; }
    const auto start = [this] {
        const std::size_t n = sv_.updates->StartAll();
        sv_.shell->Toast(n == 0 ? tr("details.bad_name") : n == 1 ? tr("updates.started_one") : trf("updates.started", {std::to_string(n)}));
    };
    const bool nand = sv_.config->install_to_nand && pinx::install::CanInstall();
    const SpaceInfo space = ReadSpace(nand);
    const std::uint64_t need = sv_.updates->LeftBytes();
    if(!space.ok || need < space.free) { start(); return; }
    dialog_.Ask(tr("updates.space_title"), trf("updates.space_text", {HumanSize(need), HumanSize(space.free), DestinationName(nand)}),
                {tr("updates.anyway"), tr("hints.cancel")}, [start](s32) { start(); });
}

void UpdatePanel::Act() {
    if(hold_ > 0) return;
    if(focus_ == OnAll) { StartAll(); return; }
    if(focus_ == OnDone) { Close(); return; }
    if(sel_ >= Count()) return;
    const auto &u = sv_.updates->All()[static_cast<std::size_t>(sel_)];
    if(Pending(sv_.queue->Find(u.item->url))) { Close(); sv_.shell->GoTo(Tab::Downloads); return; }
    sv_.shell->Toast(sv_.updates->Start(u) ? trf("dl.toast", {u.item->name}) : tr("details.bad_name"));
}

void UpdatePanel::Options() {
    if(hold_ > 0 || focus_ != OnRows || sel_ >= Count()) return;
    const auto u = sv_.updates->All()[static_cast<std::size_t>(sel_)];
    dialog_.Ask(u.item->name, u.from + kArrow + u.to, {tr("hints.details"), tr("updates.ignore"), tr("hints.cancel")}, [this, u](s32 i) {
        if(i == 0) { Close(); sv_.shell->OpenDetails(u.item); return; }
        sv_.shell->Toast(tr(sv_.updates->Ignore(u.key, u.version) ? "updates.ignored" : "settings.save_failed"));
    });
}

void UpdatePanel::OnButton(u64 k) {
    if(dialog_.Open()) { dialog_.OnButton(k); return; }
    if(k & key::B) Close();
    else if(k & key::A) Act();
    else if(k & key::Y) Options();
    else if(focus_ == OnRows) {
        if(k & key::Up) Select(sel_ - 1);
        else if(k & key::Down) { if(sel_ < Count() - 1) Select(sel_ + 1); else focus_ = OnAll; }
    }
    else if(k & key::Up) { focus_ = OnRows; Select(sel_); }
    else if(k & key::Left) focus_ = OnAll;
    else if(k & key::Right) focus_ = OnDone;
}

void UpdatePanel::OnTap(s32 x, s32 y) {
    if(dialog_.Open()) { dialog_.OnTap(x, y); return; }
    if(!Area().Has(x, y) || Done().Has(x, y)) { Close(); return; }
    if(All().Has(x, y)) { focus_ = OnAll; Act(); return; }
    for(s32 i = 0; i < Rows(); ++i) {
        if(!Row(i).Has(x, y)) continue;
        focus_ = OnRows;
        Select(top_ + i);
        // The first part is about the item; the right side, about updating it.
        if(x < Row(i).x + Row(i).w - 280) Options(); else Act();
        return;
    }
}

void UpdatePanel::OnDrag(s32 dy) {
    if(dialog_.Open() || dy == 0) return;
    focus_ = OnRows;
    Select(sel_ + dy);
}

void UpdatePanel::Draw(Canvas &c) {
    if(!open_) { dialog_.Draw(c); return; }
    const float t = c.Enter();
    {
        const Canvas::Layer pop(c, t, 0, (1 - t) * 30, 0.95f + 0.05f * t, 960, 540);
        const Box p = Area();
        const auto &all = sv_.updates->All();
        const s32 n = Count(), left = static_cast<s32>(sv_.updates->Left());
        c.Shadow(p.x, p.y, p.w, p.h, 24, 48, 0.6f);
        c.Glass(p.x, p.y, p.w, p.h, 24);
        c.TextFit(408, p.y + 32, 1104, tr(sv_.updates->All().size() == 1 ? "updates.title_one" : "updates.title"), kTitle, kText);
        const auto bytes = sv_.updates->LeftBytes();
        c.TextFit(408, p.y + 98, 1104, JoinDot({n == 1 ? tr("list.count_one") : trf("list.count", {std::to_string(n)}),
            bytes ? trf("updates.size", {HumanSize(bytes)}) : "", left < n ? trf("updates.running", {std::to_string(n - left)}) : ""}), kSmall, kText2);

        for(s32 i = 0; i < Rows(); ++i) {
            const s32 at = top_ + i;
            const auto &u = all[static_cast<std::size_t>(at)];
            const Box b = Row(i);
            const bool on = focus_ == OnRows && at == sel_ && !dialog_.Open();
            DrawTile(c, b, 16, on);
            DrawCover(c, *sv_.covers, *u.item, {b.x + 12, b.y + 12, 72, 72}, 10);
            const TransferRef transfer = sv_.queue->Find(u.item->url);
            const bool failed = transfer && transfer->state == Transfer::State::Failed;
            const std::string now = Situation(sv_, u);
            const Box go{b.x + b.w - 264, b.y + 20, 240, 56};
            DrawPill(c, go, Pending(transfer) ? now : tr(failed ? "state.retry" : "updates.update"), PillStyle::Action);
            const s32 x = b.x + 104, w = go.x - x - 24;
            if(on) c.TextSlide(x, b.y + 8, w, u.item->name, kBody, kText);
            else c.TextFit(x, b.y + 8, w, u.item->name, kBody, kText);
            if(failed) { c.TextFit(x, b.y + 50, w, now, kSmall, kErr); continue; }
            // The new version is what matters in the line.
            const std::string size = u.item->size ? "  \xC2\xB7  " + HumanSize(u.item->size) : "";
            s32 at_x = x + c.Text(x, b.y + 50, c.Fit(u.from, kSmall, 200) + kArrow, kSmall, kText2);
            at_x += c.Text(at_x, b.y + 50, c.Fit(u.to, kSmall, 240), kSmall, kText);
            c.TextFit(at_x, b.y + 50, x + w - at_x, size, kSmall, kText2);
        }
        if(n > kRows) {
            const s32 bar = Rows() * kStep - 8, h = bar * kRows / n;
            c.RoundRect(1530, Row(0).y, 6, bar, 3, {255, 255, 255, 28});
            c.RoundRect(1530, Row(0).y + (bar - h) * top_ / (n - kRows), 6, h, 3, kText2);
        }
        DrawButton(c, All(), tr(left == 0 ? "updates.see" : n == 1 ? "updates.update" : "updates.all"), ButtonStyle::Primary, focus_ == OnAll && !dialog_.Open());
        DrawButton(c, Done(), tr("hints.close"), ButtonStyle::Secondary, focus_ == OnDone && !dialog_.Open());
        const std::string hints = std::string(glyph::Y) + " " + tr("library.options") + "    " + glyph::B + " " + tr("hints.close");
        c.TextRight(1512, p.y + p.h - 48, focus_ == OnRows ? hints : std::string(glyph::B) + " " + tr("hints.close"), kSmall, kText2);
    }
    if(dialog_.Open()) { c.Veil(1); dialog_.Draw(c); }
}

}
