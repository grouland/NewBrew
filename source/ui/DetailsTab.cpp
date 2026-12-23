#include <ui/DetailsTab.hpp>

#include <algorithm>
#include <cctype>
#include <functional>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <install/NcmWrapper.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

namespace {

std::string Upper(std::string s) {
    for(char &ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

std::string SizeText(const Entry &e) { return e.size ? pinx::app::HumanSize(e.size) : ""; }

// What each option says, without repeating: "1.2.0 / 1.1.0".
std::string OfOptions(const Entry &e, const std::function<std::string(const Entry &)> &field) {
    if(e.options.empty()) return field(e);
    std::vector<std::string> seen;
    std::string out;
    for(const auto &o : e.options) {
        const std::string v = field(*o);
        if(v.empty() || std::find(seen.begin(), seen.end(), v) != seen.end()) continue;
        seen.push_back(v);
        out += (out.empty() ? "" : " / ") + v;
    }
    return out;
}

}

void DetailsTab::Open(const EntryRef &entry) {
    entry_      = sv_.catalog->Latest(entry);
    revision_   = sv_.catalog->Revision(entry_->source);
    picking_    = false;
    opened_     = motion::Now();
    reading_    = false;
    cut_        = false;
    space_wait_ = 0;
}

bool DetailsTab::ToNand() const { return Target().is_installable && sv_.config->install_to_nand && pinx::install::CanInstall(); }

void DetailsTab::Tick() {
    if(!entry_) return;
    // Another catalog may have brought the same item. Not under an open choice.
    if(const auto rev = sv_.catalog->Revision(entry_->source); rev != revision_ && !picking_) {
        revision_ = rev;
        entry_    = sv_.catalog->Latest(entry_);
    }
    if(--space_wait_ > 0) return;
    space_wait_ = 300;
    space_ = ReadSpace(ToNand());
}

DetailsTab::Action DetailsTab::GetAction() const {
    const TransferRef t = sv_.queue->Find(*entry_);
    if(t) switch(t->state) {
        case Transfer::State::Waiting:
            return {tr("details.see_queue"), ButtonStyle::Secondary, Action::SeeDownloads};
        case Transfer::State::Active:
            return {trf(t->install || t->stage >= Transfer::Stage::Unpacking ? "details.installing" : "details.downloading", {std::to_string(t->Percent())}),
                    ButtonStyle::Secondary, Action::SeeDownloads};
        case Transfer::State::Done:
            for(const auto &o : entry_->options) {
                const TransferRef other = sv_.queue->Find(o->url);
                if(!other || other->state != Transfer::State::Done)
                    return {tr("details.other_catalog"), ButtonStyle::Secondary, Action::Queue};
            }
            return {tr(t->Installed() ? "details.installed" : "details.downloaded"), ButtonStyle::Disabled, Action::None};
        case Transfer::State::Failed:
            return {tr("state.retry"), ButtonStyle::Primary, Action::Queue};
        default: break;
    }
    return {tr(entry_->is_installable ? "details.install" : "details.download"), ButtonStyle::Primary, Action::Queue};
}

void DetailsTab::Act() {
    switch(GetAction().what) {
        case Action::Queue:
            if(entry_->options.empty()) Queue(entry_);
            else OpenPicker();
            break;
        case Action::SeeDownloads: sv_.shell->GoTo(Tab::Downloads); break;
        default: break;
    }
}

void DetailsTab::Queue(const EntryRef &e) {
    sv_.queue->Add(e);
    sv_.shell->Toast(trf("dl.toast", {e->name}));
}

void DetailsTab::OpenPicker() {
    picking_    = true;
    pick_       = pick_top_ = 0;
    space_wait_ = 0;
}

void DetailsTab::MovePick(s32 d) {
    pick_       = std::clamp(pick_ + d, 0, static_cast<s32>(entry_->options.size()) - 1);
    pick_top_   = std::clamp(pick_top_, std::max(0, pick_ - kPickRows + 1), pick_);
    space_wait_ = 0;  // the target may be another storage
}

void DetailsTab::Choose() {
    const Entry &o = *entry_->options[pick_];
    if(const TransferRef t = sv_.queue->Find(o.url); t && t->state == Transfer::State::Done) return;
    const EntryRef chosen = WithOption(*entry_, o);
    picking_    = false;
    space_wait_ = 0;
    Queue(chosen);
}

void DetailsTab::OnButton(u64 k) {
    if(picking_) {
        if(k & key::B) { picking_ = false; space_wait_ = 0; }
        else if(k & key::A) Choose();
        else if(k & key::Up) MovePick(-1);
        else if(k & key::Down) MovePick(1);
        return;
    }
    if(reading_) {
        if(k & (key::B | key::Y)) reading_ = false;
        else if(k & (key::Down | key::Right | key::A)) TurnPage(1);
        else if(k & (key::Up | key::Left)) TurnPage(-1);
        return;
    }
    if(k & key::B) sv_.shell->CloseDetails();
    else if(k & key::A) Act();
    else if((k & key::Y) && cut_) { reading_ = true; page_ = 0; }
}

void DetailsTab::OnTap(s32 x, s32 y) {
    if(picking_) {
        if(!PickPanel().Has(x, y)) { picking_ = false; space_wait_ = 0; return; }
        for(s32 i = 0; i < PickRows(); ++i) {
            if(!PickRow(i).Has(x, y)) continue;
            pick_ = pick_top_ + i;
            Choose();
            return;
        }
        return;
    }
    if(reading_) {
        if(!kReader.Has(x, y)) reading_ = false;
        else TurnPage(1);
        return;
    }
    if(kBack.Has(x, y)) sv_.shell->CloseDetails();
    else if(kAction.Has(x, y)) Act();
    else if(cut_ && x >= kTextX && y >= kCover.y && y < kFooterY) { reading_ = true; page_ = 0; }
}

void DetailsTab::OnDrag(s32, s32 dy) {
    if(reading_) TurnPage(dy);
    else if(picking_ && dy != 0) MovePick(dy);
}

Hints DetailsTab::GetHints() const {
    Hints h;
    const Action a = GetAction();
    if(a.what != Action::None) h.push_back({glyph::A, a.what == Action::Queue ? a.label : tr("nav.downloads")});
    if(cut_) h.push_back({glyph::Y, tr("hints.read")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

void DetailsTab::Draw(Canvas &c) {
    const Entry &e = *entry_;
    DrawPill(c, kBack, std::string(glyph::B) + "  " + tr("hints.back"));
    {
        const float in = motion::EaseOut(motion::Progress(opened_, 0.55));
        const Canvas::Layer grow(c, in, 0, 0, 0.9f + 0.1f * in, kCover.x + kCover.w / 2, kCover.y + kCover.h / 2);
        c.Shadow(kCover.x, kCover.y, kCover.w, kCover.h, 20, 40, 0.6f);
        DrawCover(c, *sv_.covers, e, kCover, 20, CoverStore::Size::Large);
        c.Glare(kCover.x, kCover.y, kCover.w, kCover.h, 20, motion::Now() - opened_ - 0.15);
    }

    const Action a = GetAction();
    DrawButton(c, kAction, a.label, a.style, a.what != Action::None && !HasOverlay());
    c.TextFit(48, 796, 480, trf("details.dest", {Target().is_installable ? TargetName(ToNand()) : DestinationName(false)}), kSmall, kText2);
    if(space_.ok) {
        c.TextFit(48, 833, 480, trf("details.free", {pinx::app::HumanSize(space_.free)}), kSmall, kText2);
        std::uint64_t need = e.size;  // of the smallest option
        for(const auto &o : e.options) if(o->size) need = std::min(need, o->size);
        if(need > space_.free && a.what == Action::Queue)
            c.TextWrap(48, 870, 480, 2, tr("details.low_space"), kSmall, kWarn);
    }

    { const Canvas::Layer rise = Rise(c, opened_, 1); c.Text(kTextX, 184, KindName(e.source), kSmall, kText2); }
    s32 y = 224;
    const bool title_cut = c.Wrap(e.name, kHuge, kTextW, 2).cut;
    { const Canvas::Layer rise = Rise(c, opened_, 2); y += 76 * c.TextWrap(kTextX, y, kTextW, 2, e.name, kHuge, kText) + 16; }

    std::string from;
    for(const auto &o : e.options) {
        const std::string name = sv_.catalog->CatalogName(o->source, o->catalog);
        if((", " + from + ", ").find(", " + name + ", ") == std::string::npos) from += (from.empty() ? "" : ", ") + name;
    }
    const std::pair<const char *, std::string> facts[] = {
        {"list.genre", e.genre}, {"details.publisher", e.publisher}, {"details.origin", e.ported_from},
        {"list.region", e.region}, {"details.release", FormatDate(e.release_date)}, {"details.version", OfOptions(e, [](const Entry &o) { return o.version; })},
        {"details.size", OfOptions(e, SizeText)},
        {"details.format", OfOptions(e, [](const Entry &o) { return Upper(o.format); })}, {"details.catalogs", from}};
    s32 n = 0;
    for(const auto &[label, value] : facts) {
        if(value.empty()) continue;
        const Canvas::Layer rise = Rise(c, opened_, 3 + n / 2);
        const s32 x = n % 2 ? 1232 : kTextX, fy = y + n / 2 * 44;
        c.TextFit(x, fy, 210, tr(label), kSmall, kText3);
        c.TextFit(x + 220, fy, 400, value, kSmall, kText);
        ++n;
    }
    y += (n + 1) / 2 * 44 + 24;

    const s32 notes_h = e.notes.empty() ? 0 : 20 + 37 * 4;
    const std::size_t lines = static_cast<std::size_t>(std::max(1, (kTextEnd - y - notes_h) / 41));
    const std::string &desc = e.description.empty() ? tr("details.no_description") : e.description;
    cut_ = title_cut || c.Wrap(desc, kBody, kTextW, lines).cut;
    const Canvas::Layer rise = Rise(c, opened_, 7);
    y += 41 * c.TextWrap(kTextX, y, kTextW, lines, desc, kBody, e.description.empty() ? kText2 : kText);
    if(!e.notes.empty()) {
        y += 20;
        c.Text(kTextX, y, tr("details.notes"), kSmall, kText3);
        cut_ = cut_ || c.Wrap(e.notes, kSmall, kTextW, 3).cut;
        c.TextWrap(kTextX, y + 37, kTextW, 3, e.notes, kSmall, kText2);
    }
}

void DetailsTab::DrawPicker(Canvas &c) {
    const Box p = PickPanel();
    c.Shadow(p.x, p.y, p.w, p.h, 24, 48, 0.6f);
    c.Glass(p.x, p.y, p.w, p.h, 24);
    c.TextFit(408, p.y + 32, 1104, tr("pick.title"), kTitle, kText);

    const s32 n = static_cast<s32>(entry_->options.size());
    for(s32 i = 0; i < PickRows(); ++i) {
        const s32 at = pick_top_ + i;
        const Entry &o = *entry_->options[at];
        const Box b = PickRow(i);
        const TransferRef t = sv_.queue->Find(o.url);
        const bool done = t && t->state == Transfer::State::Done;
        const auto color = done ? kText3 : kText;
        DrawTile(c, b, 16, at == pick_);
        c.TextFit(b.x + 24, b.y + 8, 400, sv_.catalog->CatalogName(o.source, o.catalog), kBody, color);
        c.TextFit(b.x + 440, b.y + 10, 330, trf("pick.version", {o.version.empty() ? tr("list.unknown") : o.version}), kSmall, color);
        c.TextRight(b.x + 970, b.y + 10, c.Fit(o.size ? SizeText(o) : tr("list.unknown"), kSmall, 196), kSmall, color);
        c.TextRight(b.x + 1080, b.y + 10, c.Fit(Upper(o.format), kSmall, 90), kSmall, color);
        c.TextFit(b.x + 24, b.y + 50, 800, Unescape(o.filename), kSmall, done ? kText3 : kText2);
        if(done) c.TextRight(b.x + 1080, b.y + 50, tr(t->Installed() ? "badge.installed" : "badge.downloaded"), kSmall, kText3);
    }

    const s32 y = p.y + p.h - 60;
    const Entry &o = Target();
    const bool low = space_.ok && o.size > space_.free;
    const std::string left = low ? tr("details.low_space")
        : JoinDot({trf("details.dest", {Target().is_installable ? TargetName(ToNand()) : DestinationName(false)}),
                   space_.ok ? trf("details.free", {pinx::app::HumanSize(space_.free)}) : ""});
    std::string hints = std::string(glyph::A) + " " + tr("pick.choose") + "    " + glyph::B + " " + tr("hints.cancel");
    if(n > kPickRows) hints = std::to_string(pick_ + 1) + "/" + std::to_string(n) + "    " + hints;
    const s32 w = c.TextRight(1512, y, hints, kSmall, kText2);
    c.TextFit(408, y, 1104 - w - 32, left, kSmall, low ? kWarn : kText2);
}

std::string DetailsTab::FullText() const {
    std::string t = entry_->description;
    if(!entry_->notes.empty()) t += (t.empty() ? "" : "\n\n") + tr("details.notes") + "\n" + entry_->notes;
    return t;
}

void DetailsTab::DrawOverlay(Canvas &c) {
    const float t = c.Enter();
    const Canvas::Layer pop(c, t, 0, (1 - t) * 30, 0.95f + 0.05f * t, 960, 540);
    if(picking_) { DrawPicker(c); return; }
    c.Shadow(kReader.x, kReader.y, kReader.w, kReader.h, 24, 48, 0.6f);
    c.Glass(kReader.x, kReader.y, kReader.w, kReader.h, 24);
    c.TextFit(408, 92, 1104, entry_->name, kTitle, kText);
    const auto &all = c.Wrap(FullText(), kBody, 1104, 900).lines;
    pages_ = std::max<s32>(1, static_cast<s32>((all.size() + kPageLines - 1) / kPageLines));
    page_  = std::clamp(page_, 0, pages_ - 1);
    for(std::size_t i = 0; i < kPageLines && page_ * kPageLines + i < all.size(); ++i)
        c.Text(408, 176 + 41 * static_cast<s32>(i), all[page_ * kPageLines + i], kBody, kText);
    c.Text(408, 952, std::to_string(page_ + 1) + "/" + std::to_string(pages_), kSmall, kText2);
    c.TextRight(1512, 952, std::string("\xEE\x82\xAF\xEE\x82\xB0 ") + tr("hints.page") + "    " + glyph::B + " " + tr("hints.close"),
                kSmall, kText2);
}

}
