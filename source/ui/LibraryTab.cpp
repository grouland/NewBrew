#include <ui/LibraryTab.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <utility>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <install/NcmWrapper.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::app::HumanSize;
using pinx::i18n::tr;
using pinx::i18n::trf;
using State = LibraryStore::State;

namespace {

// An emulator has no HOME menu to put a shortcut in.
bool CanLink() {
#ifdef PNX_TEST_INPUT
    if(std::ifstream("sdmc:/switch/NewBrew/teste_alvos.txt").good()) return true;
#endif
    return pinx::install::CanInstall();
}

}

void LibraryTab::OnEnter() {
    dialog_.Close();
    panel_.Close();
    updates_.Close();
    LeaveTop();
    shown_at_ = motion::Now();
    sv_.library->Reload();
}

void LibraryTab::Tick() {
    updates_.Tick();
    if(sv_.updates->All().empty()) on_updates_ = false;
    bool moved = false;
    for(const Source s : kSources) {
        const auto rev = sv_.catalog->Revision(s);
        moved |= std::exchange(catalogs_[static_cast<std::size_t>(s)], rev) != rev;
    }
    if(moved) ReadCatalogs();
    if(moved || sv_.library->Revision() != revision_) {
        const bool first = all_.empty();
        Rebuild();
        if(first) shown_at_ = motion::Now();
    }
}

void LibraryTab::ReadCatalogs() {
    known_.clear();
    for(const Source s : kSources) {
        for(const auto &e : sv_.catalog->AllFiles(s)) {
            if(e->match_id) known_.emplace(GameOf(e->match_id), s);
            for(const auto &o : e->options) if(o->match_id) known_.emplace(GameOf(o->match_id), s);
        }
    }
}

// The console does not tell a game from a port. What this app installed is known; then
// comes the tab whose catalog has it; last, the ID: those of the eShop begin with 01,
// and the ones made up for ports usually do not.
Source LibraryTab::KindOf(const Title &t) const {
    const Entry &e = *t.entry;
    if(const auto *o = sv_.library->OriginOf(e)) return o->source;
    if(IsHomebrew(e)) return Source::Homebrew;
    if(const auto it = known_.find(GameOf(e.title_id)); it != known_.end()) return it->second;
    return e.title_id >> 56 == 1 ? Source::Games : Source::Ports;
}

std::uint64_t LibraryTab::When(const Title &t) const {
    const auto *o = sv_.library->OriginOf(*t.entry);
    return o ? std::max(o->when, t.when) : t.when;
}

void LibraryTab::Rebuild() {
    revision_ = sv_.library->Revision();
    all_.clear();
    for(const auto &t : sv_.library->Titles()) all_.push_back({t, KindOf(t)});
    Filter();
    panel_.Refresh();
}

void LibraryTab::Filter() {
    const EntryRef old = view_.empty() ? nullptr : view_[sel_].title.entry;
    view_.clear();
    shown_size_ = 0;
    for(const auto &i : all_) {
        if(!kinds_[static_cast<std::size_t>(i.kind)] || !bar_.Matches(*i.title.entry)) continue;
        view_.push_back(i);
        shown_size_ += i.title.entry->size;
    }
    SortGrid(view_, sort_, [](const Item &i) -> const Entry & { return *i.title.entry; }, [this](const Item &i) { return When(i.title); });
    // Removed: the focus stays in the same place.
    if(!old || !SelectTitle(*old)) Select(sel_);
}

void LibraryTab::Restart() {
    Filter();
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

bool LibraryTab::SelectTitle(const Entry &e) {
    const auto it = std::find_if(view_.begin(), view_.end(), [&](const Item &i) { return SameTitle(*i.title.entry, e); });
    if(it == view_.end()) return false;
    Select(static_cast<s32>(it - view_.begin()));
    return true;
}

// ---- Filters --------------------------------------------------------------------

void LibraryTab::OpenPanel() {
    panel_.Show([this] { return MakePages(); }, [this](s32 page, s32 i) {
        if(page == Order) sort_ = static_cast<SortBy>(i);
        else kinds_[static_cast<std::size_t>(i)] = !kinds_[static_cast<std::size_t>(i)];
        Restart();
    }, [this](s32) { kinds_.fill(true); Restart(); });
}

std::vector<FilterPanel::Page> LibraryTab::MakePages() const {
    FilterPanel::Page kinds{tr("library.kinds"), {}, false, "", tr("library.all_kinds")};
    for(const Source s : kSources)
        kinds.options.push_back({TabName(s), static_cast<s32>(std::count_if(all_.begin(), all_.end(), [s](const Item &i) { return i.kind == s; })),
                                 kinds_[static_cast<std::size_t>(s)]});
    return {std::move(kinds), OrderPage(sort_)};
}

void LibraryTab::OnBar(GridBar::Action a) {
    if(a == GridBar::Action::Filters) OpenPanel();
    if(a != GridBar::Action::Changed) return;
    Restart();
    if(!view_.empty()) bar_.Leave();  // to what was found
}

void LibraryTab::MessageAction() {
    if(all_.empty()) { sv_.library->Reload(); return; }
    bar_.SetText("");
    kinds_.fill(true);
    Restart();
}

// ---- What is done with an item ------------------------------------------------------

bool LibraryTab::Busy(const Entry &e) const {
    return IsHomebrew(e) ? sv_.queue->Unpacking() : sv_.queue->Installing(e.title_id);
}

void LibraryTab::Play() {
    const EntryRef e = view_[sel_].title.entry;
    if(sv_.library->Writing()) { sv_.shell->Toast(tr("library.wait")); return; }
    if(Busy(*e)) { sv_.shell->Toast(tr("library.installing")); return; }
    sv_.shell->Launch(e);
}

void LibraryTab::ShowOptions() {
    const Item item = view_[sel_];
    const EntryRef e = item.title.entry;
    const UpdateStore::Update *u = sv_.updates->For(*e);
    const TransferRef t = u ? sv_.queue->Find(u->item->url) : nullptr;
    const bool update = u && !(t && t->Pending());
    std::vector<std::string> labels{tr("library.play"), tr(IsHomebrew(*e) ? "library.delete" : "library.remove"), tr("hints.cancel")};
    const bool link = IsHomebrew(*e) && CanLink();
    if(link) labels.insert(labels.begin() + 1, tr("library.link"));
    if(update) labels.insert(labels.begin(), trf("details.update_to", {u->to}));
    dialog_.Ask(e->name, JoinDot({KindName(item.kind), e->publisher, e->version, e->size ? HumanSize(e->size) : ""}),
                std::move(labels), [this, e, update, link](s32 i) {
                    // The list may have changed while the panel was open.
                    if(!SelectTitle(*e)) return;
                    if(update && i == 0) {
                        if(const auto *now = sv_.updates->For(*e)) sv_.shell->Toast(sv_.updates->Start(*now) ? trf("dl.toast", {now->item->name}) : tr("details.bad_name"));
                        return;
                    }
                    if(update) --i;
                    if(i == 0) Play(); else if(link && i == 1) MakeShortcut(e); else AskRemove();
                });
}

void LibraryTab::MakeShortcut(const EntryRef &e) {
    if(sv_.library->Writing()) { sv_.shell->Toast(tr("library.wait")); return; }
    if(sv_.queue->Installing()) { sv_.shell->Toast(tr("library.installing")); return; }
    sv_.queue->SetHold(true);
    sv_.library->MakeShortcut(e, sv_.config->install_to_nand);
    sv_.shell->Toast(trf("library.linking", {e->name}));
}

void LibraryTab::AskRemove() {
    const Title t = view_[sel_].title;
    const EntryRef e = t.entry;
    if(sv_.library->Writing()) { sv_.shell->Toast(tr("library.wait")); return; }
    if(!IsHomebrew(*e) && LibraryStore::IsRunning(*e)) { sv_.shell->Toast(tr("library.running")); return; }
    if(Busy(*e)) { sv_.shell->Toast(tr("library.installing")); return; }
    const auto remove = [this, e](const std::string &folder) {
        // An installation may have started while the question was open.
        if(Busy(*e)) { sv_.shell->Toast(tr("library.installing")); return; }
        sv_.queue->SetHold(true);
        sv_.library->Remove(e, folder);
    };
    if(IsHomebrew(*e)) {
        const std::string card = "sdmc:";
        const std::string title = trf("library.delete_title", {e->name});
        if(t.folder.empty())
            dialog_.Ask(title, trf("library.delete_text", {e->url.substr(card.size())}), {tr("library.delete"), tr("hints.cancel")}, [remove](s32) { remove(""); });
        else
            dialog_.Ask(title, trf("library.delete_folder_text", {t.folder.substr(card.size())}),
                        {tr("library.delete_folder"), tr("library.delete_nro"), tr("hints.cancel")},
                        [remove, folder = t.folder](s32 i) { remove(i == 0 ? folder : ""); });
        return;
    }
    const std::string where = JoinDot({t.sd ? trf("library.in", {HumanSize(t.sd), DestinationName(false)}) : "",
                                       t.nand ? trf("library.in", {HumanSize(t.nand), DestinationName(true)}) : ""});
    dialog_.Ask(trf("library.remove_title", {e->name}), (where.empty() ? "" : where + ". ") + tr("library.remove_text"),
                {tr("library.remove"), tr("hints.cancel")}, [remove](s32) { remove(""); });
}

// ---- Input ----------------------------------------------------------------------

void LibraryTab::OnButton(u64 k) {
    if(panel_.Open()) { panel_.OnButton(k); return; }
    if(dialog_.Open()) { dialog_.OnButton(k); return; }
    if(updates_.Open()) { updates_.OnButton(k); return; }
    if((k & key::X) && !all_.empty()) { OpenPanel(); return; }
    if(on_updates_) {
        if(k & key::A) updates_.Show();
        else if(k & (key::B | key::Down)) on_updates_ = false;
        else if(k & key::Right) { on_updates_ = false; bar_.Enter(); }
        return;
    }
    if(bar_.Focused()) {
        if((k & key::Left) && bar_.AtStart() && updates_box_.w > 0) { LeaveTop(); on_updates_ = true; return; }
        OnBar(bar_.OnButton(k));
        return;
    }
    if(k & key::B) {
        if(sel_ > 0) Select(0);
        else sv_.shell->GoTo(Tab::Discover);
        return;
    }
    if(ShowsMessage()) {
        if(k & key::A) MessageAction();
        else if((k & key::Up) && !all_.empty()) bar_.Enter();
        return;
    }
    if(view_.empty()) return;
    if(k & key::A) { Play(); return; }
    if(k & key::Y) { ShowOptions(); return; }

    const s32 n = static_cast<s32>(view_.size()), last_row = (n - 1) / kCols, row = sel_ / kCols;
    if((k & key::Left) && sel_ > 0) Select(sel_ - 1);
    else if((k & key::Right) && sel_ < n - 1) Select(sel_ + 1);
    else if(k & key::Up) { if(row > 0) Select(sel_ - kCols); else if(updates_box_.w > 0 && sel_ < kCols / 2) on_updates_ = true; else bar_.Enter(); }
    else if((k & key::Down) && row < last_row) Select(std::min(sel_ + kCols, n - 1));
    else if(k & (key::ZL | key::ZR)) {
        const s32 d = (k & key::ZR) ? kRows : -kRows;
        top_ = std::clamp(top_ + d, 0, std::max(0, last_row - kRows + 1));
        Select(std::min(std::clamp(row + d, 0, last_row) * kCols + sel_ % kCols, n - 1));
    }
}

void LibraryTab::OnTap(s32 x, s32 y) {
    if(panel_.Open()) { panel_.OnTap(x, y); return; }
    if(dialog_.Open()) { dialog_.OnTap(x, y); return; }
    if(updates_.Open()) { updates_.OnTap(x, y); return; }
    if(updates_box_.Has(x, y)) { LeaveTop(); updates_.Show(); return; }
    if(!all_.empty()) if(const auto a = bar_.OnTap(x, y); a != GridBar::Action::None) { OnBar(a); return; }
    if(ShowsMessage()) {
        if(MessageButton().Has(x, y)) MessageAction();
        return;
    }
    if(view_.empty()) return;
    if(x < kMargin || y < kGridY || y >= Bottom()) return;
    const s32 col = (x - kMargin) / Grid::StepX(), i = (top_ + (y - kGridY) / Grid::StepY()) * kCols + col;
    if(col >= kCols || (x - kMargin) % Grid::StepX() >= Grid::Cell() || i >= static_cast<s32>(view_.size())) return;
    LeaveTop();
    Select(i);
    ShowOptions();  // a stray touch must not close the app
}

void LibraryTab::OnDrag(s32, s32 dy) {
    if(panel_.Open()) { panel_.OnDrag(dy); return; }
    if(updates_.Open()) { updates_.OnDrag(dy); return; }
    if(dialog_.Open() || view_.empty()) return;
    const s32 last_row = (static_cast<s32>(view_.size()) - 1) / kCols;
    top_ = std::clamp(top_ + dy, 0, std::max(0, last_row - kRows + 1));
    Select(std::clamp(sel_ / kCols, top_, top_ + kRows - 1) * kCols + sel_ % kCols);
}

Hints LibraryTab::GetHints() const {
    if(bar_.Focused()) return bar_.GetHints();
    if(on_updates_) return {{glyph::A, tr("updates.list")}, {glyph::B, tr("hints.back")}};
    Hints h;
    if(ShowsMessage()) h.push_back({glyph::A, tr("hints.select_ok")});
    else if(!view_.empty()) h = {{glyph::A, tr("library.play")}, {glyph::Y, tr("library.options")}};
    if(!all_.empty()) h.push_back({glyph::X, tr("list.filters")});
    if(!view_.empty()) h.push_back({std::string(glyph::ZL) + " " + glyph::ZR, tr("hints.jump")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

// ---- Drawing --------------------------------------------------------------------

void LibraryTab::Draw(Canvas &c) {
    updates_box_ = {};
    const s32 x = kMargin + c.Text(kMargin, 116, tr("nav.library"), kTitle, kText) + 20;
    char code[32] = "";
    if(const Result rc = sv_.library->Error(); R_FAILED(rc))
        std::snprintf(code, sizeof(code), "%04d-%04d", static_cast<int>(2000 + R_MODULE(rc)), static_cast<int>(R_DESCRIPTION(rc)));
    const s32 kinds = KindCount();
    if(!all_.empty()) bar_.Draw(c, kinds == kSourceCount ? tr("list.filters") : trf("list.filters_n", {std::to_string(kinds)}), HasOverlay());
    if(ShowsMessage()) {
        if(!all_.empty()) {
            DrawMessage(c, tr("state.nomatch_title"), "", tr("state.clear_filters"), !bar_.Focused());
        } else if(sv_.library->GetState() == State::Error) {
            DrawMessage(c, tr("library.error_title"), trf("library.error_text", {code}), tr("state.retry"));
        } else {
            DrawMessage(c, tr("library.empty_title"), tr("library.empty_text"), tr("library.refresh"));
        }
        return;
    }
    if(view_.empty()) {
        c.Text(x, 122, tr("browse.loading"), kHead, kText2);
        for(s32 i = 0; i < kCols * 3; ++i)
            c.Skeleton(kMargin + i % kCols * Grid::StepX(), kGridY + i / kCols * Grid::StepY(), Grid::Cell(), Grid::Cell(), 14);
        return;
    }

    const s32 n = static_cast<s32>(view_.size());
    const std::string count = view_.size() != all_.size() ? trf("list.count_filtered", {std::to_string(n), std::to_string(all_.size())})
        : n == 1 ? tr("list.count_one") : trf("list.count", {std::to_string(n)});
    s32 room = GridBar::FieldBox().x - x - 16;
    if(const s32 waiting = static_cast<s32>(sv_.updates->All().size()); waiting > 0) {
        const std::string label = waiting == 1 ? tr("updates.short_one") : trf("updates.short", {std::to_string(waiting)});
        const s32 w = c.Width(label, kSmall) + 56;
        updates_box_ = {GridBar::FieldBox().x - 24 - w, 116, w, 60};
        const bool on = on_updates_ && !HasOverlay();
        if(on) c.Halo(updates_box_.x, 116, w, 60, 30);
        c.RoundRect(updates_box_.x, 116, w, 60, 30, kText);
        c.TextCenter(updates_box_.x, 116, w, 60, label, kSmall, kOnLight);
        room = updates_box_.x - x - 24;
    }
    // Beside the button, only what fits whole.
    std::string total = JoinDot({count, HumanSize(shown_size_), code[0] ? trf("library.no_titles", {code}) : ""});
    if(updates_box_.w > 0 && c.Width(total, kHead) > room) total = count;
    c.TextFit(x, 122, room, total, kHead, kText2);

    const s32 off = static_cast<s32>(scroll_.To(static_cast<float>(top_ * Grid::StepY()), 24));
    const s32 from = std::max(0, off - 140) / Grid::StepY() * kCols, to = std::min(n, ((off + Bottom() - kGridY) / Grid::StepY() + 1) * kCols);
    c.Clip(0, 188, kScreenW, Bottom() - 188);
    // The focused one last: it covers its neighbors.
    for(const bool front : {false, true}) for(s32 i = from; i < to; ++i) {
        const Entry &e = *view_[i].title.entry;
        const s32 cx = kMargin + i % kCols * Grid::StepX(), cy = kGridY + i / kCols * Grid::StepY();
        const bool on = i == sel_ && !HasOverlay() && !bar_.Focused() && !on_updates_;
        if(on != front) continue;
        const bool leaving = sv_.library->Removing() && SameTitle(*sv_.library->Removing(), e);
        const Canvas::Layer rise = Rise(c, shown_at_, std::min((i - from) % kCols + (i - from) / kCols * 2, 9));
        const Canvas::Layer scroll(c, leaving ? 0.45f : 1, 0, static_cast<float>(-off));
        DrawCard(c, *sv_.covers, e, {cx, cy, Grid::Cell(), Grid::Cell()}, 14, on);
        const auto *update = sv_.updates->For(e);
        if(update) DrawBadge(c, cx, cy, tr("badge.update"), true);
        else if(view_[i].kind != Source::Games) DrawBadge(c, cx, cy, KindName(view_[i].kind));
        if(on) c.TextSlide(cx, cy + Grid::Cell() + 8, Grid::Cell(), e.name, kSmall, kText);
        else c.TextFit(cx, cy + Grid::Cell() + 8, Grid::Cell(), e.name, kSmall, kText);
        std::string below = leaving ? tr("library.removing") : JoinDot({e.size ? HumanSize(e.size) : "", e.version});
        if(update && !leaving) {
            // The new version is what matters: without room for both, it stays.
            below = update->from + " \xE2\x86\x92 " + update->to;
            if(c.Width(below, kSmall) > Grid::Cell()) below = "\xE2\x86\x92 " + update->to;
        }
        c.TextFit(cx, cy + Grid::Cell() + 45, Grid::Cell(), below, kSmall, kText2);
    }
    c.FadeDown(0, Bottom() - 90, kScreenW, 90, kBg);
    c.Unclip();
    for(s32 i = to; i < std::min(n, to + kCols); ++i) sv_.covers->Get(view_[i].title.entry->icon_url, CoverStore::Size::Thumb);

    Grid::DrawScroll(c, (n + kCols - 1) / kCols, off);
}

}
