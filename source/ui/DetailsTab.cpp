#include <ui/DetailsTab.hpp>

#include <algorithm>
#include <cctype>

#include <app/Format.hpp>
#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

void DetailsTab::Open(const EntryRef &entry) {
    entry_      = entry;
    reading_    = false;
    cut_        = false;
    space_wait_ = 0;
}

bool DetailsTab::ToNand() const { return entry_->is_installable && sv_.config->install_to_nand; }

void DetailsTab::Tick() {
    if(!entry_ || --space_wait_ > 0) return;
    space_wait_ = 300;
    space_ = ReadSpace(ToNand());
}

DetailsTab::Action DetailsTab::GetAction() const {
    const TransferRef t = sv_.queue->Find(entry_->url);
    if(t) switch(t->state) {
        case Transfer::State::Waiting:
            return {tr("details.see_queue"), ButtonStyle::Secondary, Action::SeeDownloads};
        case Transfer::State::Active:
            return {trf(t->install ? "details.installing" : "details.downloading", {std::to_string(t->Percent())}),
                    ButtonStyle::Secondary, Action::SeeDownloads};
        case Transfer::State::Done:
            return {tr(t->install ? "details.installed" : "details.downloaded"), ButtonStyle::Disabled, Action::None};
        case Transfer::State::Failed:
            return {tr("state.retry"), ButtonStyle::Primary, Action::Queue};
        default: break;
    }
    return {tr(entry_->is_installable ? "details.install" : "details.download"), ButtonStyle::Primary, Action::Queue};
}

void DetailsTab::Act() {
    switch(GetAction().what) {
        case Action::Queue:
            sv_.queue->Add(entry_);
            sv_.shell->Toast(trf("dl.toast", {entry_->name}));
            break;
        case Action::SeeDownloads: sv_.shell->GoTo(Tab::Downloads); break;
        default: break;
    }
}

void DetailsTab::OnButton(u64 k) {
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
    if(reading_) {
        if(!kReader.Has(x, y)) reading_ = false;
        else TurnPage(1);
        return;
    }
    if(kBack.Has(x, y)) sv_.shell->CloseDetails();
    else if(kAction.Has(x, y)) Act();
    else if(cut_ && x >= kTextX && y >= kCover.y && y < kFooterY) { reading_ = true; page_ = 0; }
}

void DetailsTab::OnDrag(s32, s32 dy) { if(reading_) TurnPage(dy); }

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
    DrawPill(c, kBack, std::string(glyph::B) + "  " + tr("hints.back"), kSurface, kText, kSmall);
    DrawCover(c, *sv_.covers, e, kCover, 16, kBg, CoverStore::Size::Large);

    const Action a = GetAction();
    DrawButton(c, kAction, a.label, a.style, a.what != Action::None && !reading_, kBg);
    c.TextFit(48, 796, 480, trf("details.dest", {DestinationName(ToNand())}), kSmall, kText2);
    if(space_.ok) {
        c.TextFit(48, 833, 480, trf("details.free", {pinx::app::HumanSize(space_.free)}), kSmall, kText2);
        if(e.size > space_.free && a.what == Action::Queue)
            c.TextWrap(48, 870, 480, 2, tr("details.low_space"), kSmall, kWarn);
    }

    c.Text(kTextX, 184, KindName(e.source), kSmall, kText2);
    s32 y = 224;
    const bool title_cut = c.Wrap(e.name, kHuge, kTextW, 2).cut;
    y += 76 * c.TextWrap(kTextX, y, kTextW, 2, e.name, kHuge, kText) + 16;

    std::string format = e.format;
    for(char &ch : format) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    const std::pair<const char *, std::string> facts[] = {
        {"list.genre", e.genre}, {"details.publisher", e.publisher}, {"details.origin", e.ported_from},
        {"list.region", e.region}, {"details.release", FormatDate(e.release_date)}, {"details.version", e.version},
        {"details.size", e.size ? pinx::app::HumanSize(e.size) : ""}, {"details.format", format}};
    s32 n = 0;
    for(const auto &[label, value] : facts) {
        if(value.empty()) continue;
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
    y += 41 * c.TextWrap(kTextX, y, kTextW, lines, desc, kBody, e.description.empty() ? kText2 : kText);
    if(!e.notes.empty()) {
        y += 20;
        c.Text(kTextX, y, tr("details.notes"), kSmall, kText3);
        cut_ = cut_ || c.Wrap(e.notes, kSmall, kTextW, 3).cut;
        c.TextWrap(kTextX, y + 37, kTextW, 3, e.notes, kSmall, kText2);
    }
}

std::string DetailsTab::FullText() const {
    std::string t = entry_->description;
    if(!entry_->notes.empty()) t += (t.empty() ? "" : "\n\n") + tr("details.notes") + "\n" + entry_->notes;
    return t;
}

void DetailsTab::DrawOverlay(Canvas &c) {
    c.Rect(0, 0, kScreenW, kScreenH, kDim);
    c.RoundRect(kReader.x, kReader.y, kReader.w, kReader.h, 16, kSurface);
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
