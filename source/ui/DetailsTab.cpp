#include <ui/DetailsTab.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <functional>
#include <string_view>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <app/Version.hpp>
#include <install/NcmWrapper.hpp>
#include <ui/UpdateStore.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

namespace {

constexpr const char *kLeftArrow = "←", *kRightArrow = "→";

std::string Upper(std::string s) {
    for(char &ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

std::string SizeText(const Entry &e) { return e.size ? pinx::app::HumanSize(e.size) : ""; }

std::vector<std::uint64_t> VersionNumbers(std::string_view text) {
    if(text.starts_with('v') || text.starts_with('V')) text.remove_prefix(1);
    std::vector<std::uint64_t> result;
    while(!text.empty()) {
        const auto dot = text.find('.');
        const auto part = text.substr(0, dot);
        std::uint64_t n = 0;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), n);
        if(error != std::errc{} || end != part.data() + part.size()) return {};
        result.push_back(n);
        if(dot == std::string_view::npos) break;
        text.remove_prefix(dot + 1);
        if(text.empty()) return {};
    }
    return result;
}

bool SameEdition(const Entry &a, const Entry &b) {
    return a.match_id == b.match_id && a.region == b.region && a.version == b.version;
}

bool Locked(const TransferRef &t) {
    return t && (t->Pending() || t->state == Transfer::State::Done);
}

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
    pickers_.clear();
    focus_ = Focus::Action;
    opened_     = motion::Now();
    reading_    = false;
    cut_        = false;
    space_wait_ = 0;
    gallery_ = false;
    shot_ = shot_at_ = 0;
    screenshots_.clear();
    metadata_.reset();
    presentation_.reset();
    metadata_lookup_.Start(entry_->title_id, pinx::catalog::LanguageOf(sv_.config->language));
    CountAddOns();
    FixFocus();
}

void DetailsTab::CountAddOns() {
    dlc_count_    = MakeRows(Choice::Dlcs).size();
    update_count_ = MakeRows(Choice::Updates).size();
}

void DetailsTab::Close() {
    metadata_lookup_.Cancel();
    metadata_.reset();
    presentation_.reset();
    screenshots_.clear();
    pickers_.clear();
    gallery_ = false;
}

void DetailsTab::RebuildPresentation() {
    if(!metadata_) return;
    presentation_ = Present(*entry_, *metadata_);
    if(!gallery_) UpdateScreenshots();
}

Entry DetailsTab::Present(const Entry &e, const DetailMetadataResult &found) {
    using pinx::catalog::GameMetadata;
    Entry view = e;
    const auto preferred = [&](std::string GameMetadata::*field) -> const std::string & {
        const auto &online = found.online.*field;
        return online.empty() ? found.offline.*field : online;
    };
    const auto &name = found.online.name;
    if(view.name_from_filename && (view.title_id & 0x1fff) == 0 && !name.empty()) view.name = name;
    const auto &genre = preferred(&GameMetadata::genre);
    if((view.genre.empty() || view.genre_is_fallback) && !genre.empty()) view.genre = genre;
    if(view.description.empty()) view.description = preferred(&GameMetadata::description);
    if(view.publisher.empty()) view.publisher = preferred(&GameMetadata::publisher);
    const auto &icon = preferred(&GameMetadata::icon);
    if((view.icon_url.empty() || view.icon_is_fallback) && !icon.empty() && view.icon_url != icon) {
        if(!view.icon_url.empty()) view.alternate_icon_url = view.icon_url;
        view.icon_url = icon;
    }
    return view;
}

std::vector<std::string> DetailsTab::Shots(const DetailMetadataResult &found, bool &online) {
    online = !found.online.screenshots.empty();
    const auto &images = online ? found.online.screenshots : found.offline.screenshots;
    if(!images.empty()) return {images.begin(), images.begin() + std::min(images.size(), kMaxScreenshots)};
    online = !found.online.banner.empty();
    const auto &banner = online ? found.online.banner : found.offline.banner;
    return banner.empty() ? std::vector<std::string>{} : std::vector<std::string>{banner};
}

std::string DetailsTab::ShotsFrom(const std::string &url, bool online) {
    const char *source = online ? "NLib" : url.starts_with("https://img-eshop.cdn.nintendo.net/") ? "Nintendo eShop" : nullptr;
    return source ? trf("details.screenshot_source", {source}) : "";
}

void DetailsTab::UpdateScreenshots() {
    screenshots_.clear();
    if(metadata_) screenshots_ = Shots(*metadata_, screenshots_online_);
}

void DetailsTab::OpenGallery(s32 at) {
    if(screenshots_.empty()) return;
    shot_ = std::clamp(at, 0, static_cast<s32>(screenshots_.size()) - 1);
    gallery_ = true;
}

void DetailsTab::CloseGallery() {
    gallery_ = false;
    if(focus_ == Focus::Shots) shot_at_ = std::min(shot_, kShots - 1);
    UpdateScreenshots();
}

void DetailsTab::MoveShot(s32 step) {
    shot_ = std::clamp(shot_ + step, 0, static_cast<s32>(screenshots_.size()) - 1);
}

bool DetailsTab::ToNand(const Services &sv, const Entry &e) { return e.is_installable && sv.config->install_to_nand && pinx::install::CanInstall(); }

const Entry &DetailsTab::Target() const {
    if(!pickers_.empty()) {
        const auto &picker = pickers_.back();
        if(!picker.rows.empty()) return *picker.rows[picker.selected].file;
    }
    return *entry_;
}

void DetailsTab::Tick() {
    if(!entry_) return;
    bool redraw = false;
    if(const auto rev = sv_.catalog->Revision(entry_->source); rev != revision_) {
        revision_ = rev;
        entry_    = sv_.catalog->Latest(entry_);
        CountAddOns();
        RefreshPickers();
        redraw = true;
    }
    if(auto result = metadata_lookup_.Take()) { metadata_ = std::move(*result); redraw = true; }
    if(redraw) RebuildPresentation();
    if(pickers_.empty()) FixFocus();
    if(--space_wait_ > 0) return;
    space_wait_ = 300;
    space_ = ReadSpace(ToNand());
}

DetailsTab::Action DetailsTab::ActionFor(const Services &sv, const Entry &e) {
    if(e.url.empty() && std::none_of(e.options.begin(), e.options.end(), [](const EntryRef &o) { return !o->url.empty(); }))
        return {tr("details.game_unavailable"), ButtonStyle::Disabled, Action::None};
    const TransferRef t = sv.queue->Find(e);
    if(t) switch(t->state) {
        case Transfer::State::Waiting:
            return {tr("details.see_queue"), ButtonStyle::Secondary, Action::SeeDownloads};
        case Transfer::State::Active:
            return {PercentText(*t), ButtonStyle::Secondary, Action::SeeDownloads, t};
        case Transfer::State::Done:
            for(const auto &o : e.options) {
                const TransferRef other = sv.queue->Find(o->url);
                if(!o->url.empty() && !Locked(other))
                    return {tr("details.other_catalog"), ButtonStyle::Secondary, Action::Queue};
            }
            return {tr(t->Installed() ? "details.installed" : "details.downloaded"), ButtonStyle::Disabled, Action::None};
        case Transfer::State::Failed:
            return {tr("state.retry"), ButtonStyle::Primary, Action::Queue};
        default: break;
    }
    if(const auto *u = sv.updates->For(e)) {
        const TransferRef now = sv.queue->Find(u->item->url);
        if(!now || !now->Pending()) return {trf("details.update_to", {u->to}), ButtonStyle::Primary, Action::Update};
        if(now->state == Transfer::State::Waiting) return {tr("details.see_queue"), ButtonStyle::Secondary, Action::SeeDownloads};
        return {PercentText(*now), ButtonStyle::Secondary, Action::SeeDownloads, now};
    }
    if(sv.updates->Installed(e)) return {tr("details.again"), ButtonStyle::Secondary, Action::Queue};
    return {tr(e.is_installable ? "details.install" : "details.download"), ButtonStyle::Primary, Action::Queue};
}

void DetailsTab::Act() {
    switch(GetAction().what) {
        case Action::Queue: {
            const auto &options = entry_->options;
            if(options.empty()) Queue(entry_);
            else if(options.size() == 1) Queue(WithOption(*entry_, *options.front()));
            else {
                OpenPicker(SameEditions(*entry_) ? Choice::Sources : Choice::Editions);
            }
            break;
        }
        case Action::Update: if(const auto *u = sv_.updates->For(*entry_)) Queue(u->item); break;
        case Action::SeeDownloads: sv_.shell->GoTo(Tab::Downloads); break;
        default: break;
    }
}

bool DetailsTab::SameEditions(const Entry &e) {
    return std::all_of(e.options.begin(), e.options.end(), [&](const EntryRef &o) { return SameEdition(*o, *e.options.front()); });
}

void DetailsTab::Queue(const EntryRef &e) {
    if(e->url.empty() || Locked(sv_.queue->Find(e->url))) return;
    sv_.shell->Toast(sv_.queue->Add(e) ? trf("dl.toast", {e->name}) : tr("details.bad_name"));
}

std::pair<const char *, const std::string &> DetailsTab::Notes() const {
    return entry_->changes.empty() ? std::pair<const char *, const std::string &>{"details.notes", entry_->notes}
                                   : std::pair<const char *, const std::string &>{"details.changes", entry_->changes};
}

bool DetailsTab::IsHere(const Services &sv, const Entry &e, const Entry &update) {
    const Title *title = sv.updates->Installed(e);
    const auto number = pinx::app::PackageNumber(Unescape(update.filename), update.version);
    return title && title->number && number && *number > 0 && *number <= *title->number;
}

bool DetailsTab::Loading(const Services &sv, Source s) {
    const auto &listing = sv.catalog->Current(s);
    return listing.state == CatalogStore::State::Loading || listing.loading > 0 || sv.catalog->ScanLeft() > 0;
}

std::string DetailsTab::AddOnLabel(Focus button) const {
    const bool dlcs = button == Focus::Dlcs;
    std::string text = tr(dlcs ? "details.dlcs" : "details.updates");
    if(!LoadingContent()) text += " (" + std::to_string(dlcs ? dlc_count_ : update_count_) + ")";
    return text;
}

void DetailsTab::FixFocus() {
    // What had the focus may be gone, and a button that does nothing never has it.
    if(focus_ == Focus::Shots ? Shots() == 0 : focus_ != Focus::Action && AddOnBox(focus_).w == 0) focus_ = Focus::Action;
    if(focus_ == Focus::Action && GetAction().what == Action::None) focus_ = HasAddOns() ? FirstAddOn() : Shots() > 0 ? Focus::Shots : Focus::Action;
    shot_at_ = std::clamp(shot_at_, 0, std::max(0, Shots() - 1));
}

void DetailsTab::ActivateFocus() {
    if(focus_ == Focus::Action) Act();
    else if(focus_ == Focus::Shots) OpenGallery(shot_at_);
    else OpenPicker(focus_ == Focus::Dlcs ? Choice::Dlcs : Choice::Updates);
}

std::vector<DetailsTab::Row> DetailsTab::RowsOf(const EntryRef &entry, Choice kind, const Row *parent) {
    std::vector<Row> rows;
    if(kind == Choice::Editions || kind == Choice::Sources) {
        const auto &owner = parent ? parent->owner : entry;
        const auto &files = parent ? parent->sources : owner->options;
        for(const auto &file : files) if(!file->url.empty()) rows.push_back({owner, file, {}});
    } else if(kind == Choice::Dlcs) {
        for(const auto &item : entry->dlcs) {
            std::vector<EntryRef> sources;
            for(const auto &file : item->options) if(!file->url.empty()) sources.push_back(file);
            if(sources.empty() && item->url.empty()) continue;
            const auto file = sources.empty() ? item : sources.front();
            rows.push_back({item, file, std::move(sources)});
        }
        std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.owner->key < b.owner->key; });
    } else {
        for(const auto &item : entry->updates) {
            if(item->options.empty()) {
                if(!item->url.empty()) rows.push_back({item, item, {}});
                continue;
            }
            const auto first = rows.size();
            for(const auto &file : item->options) {
                if(file->url.empty()) continue;
                auto row = std::find_if(rows.begin() + first, rows.end(), [&](const Row &r) { return r.file->version == file->version; });
                if(row == rows.end()) rows.push_back({item, file, {file}});
                else row->sources.push_back(file);
            }
        }
        std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
            const auto x = VersionNumbers(a.file->version), y = VersionNumbers(b.file->version);
            return x != y ? x > y : a.owner->key < b.owner->key;
        });
    }
    return rows;
}

TransferRef DetailsTab::TransferFor(const Services &sv, const Row &row) {
    TransferRef best = sv.queue->Find(row.file->url);
    for(const auto &file : row.sources) {
        if(const auto t = sv.queue->Find(file->url); t && (!best || t->Rank() > best->Rank())) best = t;
    }
    return best;
}

void DetailsTab::OpenPicker(Choice kind, const Row *parent) {
    auto rows = MakeRows(kind, parent);
    const auto first = std::find_if(rows.begin(), rows.end(), [&](const Row &r) { return !Locked(TransferFor(r)); });
    const s32 selection = first == rows.end() ? 0 : static_cast<s32>(first - rows.begin());
    pickers_.push_back({kind, std::move(rows), selection});
    MovePick(0);
}

void DetailsTab::ClosePicker() {
    pickers_.pop_back();
    space_wait_ = 0;
}

// The selected row is shown, and the last page is full: the list may have shrunk.
void DetailsTab::KeepInView(Picker &p) {
    const s32 n = static_cast<s32>(p.rows.size());
    p.top = std::clamp(p.top, std::max(0, p.selected - kPickRows + 1), std::min(p.selected, std::max(0, n - kPickRows)));
}

void DetailsTab::RefreshPickers() {
    const auto refresh = [&](Picker &picker, const Row *parent) {
        auto rows = MakeRows(picker.kind, parent);
        if(!picker.rows.empty() && !rows.empty()) {
            const auto &before = picker.rows[picker.selected];
            const auto at = std::find_if(rows.begin(), rows.end(), [&](const Row &row) {
                if(row.file->url == before.file->url) return true;
                if(picker.kind != Choice::Dlcs && picker.kind != Choice::Updates) return false;
                return row.owner->match_id != 0 && row.owner->match_id == before.owner->match_id &&
                       (picker.kind == Choice::Dlcs || row.file->version == before.file->version);
            });
            if(at != rows.end()) picker.selected = static_cast<s32>(at - rows.begin());
        }
        picker.rows = std::move(rows);
        picker.selected = std::clamp(picker.selected, 0, std::max(0, static_cast<s32>(picker.rows.size()) - 1));
        KeepInView(picker);
    };
    if(pickers_.empty()) return;
    auto &first = pickers_.front();
    refresh(first, nullptr);
    if(pickers_.size() > 1) {
        if(first.rows.empty()) ClosePicker();
        else refresh(pickers_.back(), &first.rows[first.selected]);
    }
    space_wait_ = 0;
}

void DetailsTab::MovePick(s32 d) {
    auto &picker = pickers_.back();
    picker.selected = std::clamp(picker.selected + d, 0, std::max(0, static_cast<s32>(picker.rows.size()) - 1));
    KeepInView(picker);
    space_wait_ = 0;
}

void DetailsTab::Choose() {
    const auto &picker = pickers_.back();
    if(picker.rows.empty()) return;
    const auto &row = picker.rows[picker.selected];
    if(Locked(TransferFor(row))) return;
    if(row.sources.size() > 1) {
        OpenPicker(Choice::Sources, &row);
        return;
    }
    Queue(WithOption(*row.owner, *row.file));
    if(picker.kind == Choice::Sources || picker.kind == Choice::Editions) ClosePicker();
    space_wait_ = 0;
}

void DetailsTab::OnButton(u64 k) {
    if(gallery_) {
        if(k & (key::B | key::X)) CloseGallery();
        else if(k & key::Left) MoveShot(-1);
        else if(k & key::Right) MoveShot(1);
        return;
    }
    if(!pickers_.empty()) {
        if(k & key::B) ClosePicker();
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
    else if(k & key::A) ActivateFocus();
    else if((k & key::Y) && cut_) { reading_ = true; page_ = 0; }
    else if(k & key::X) OpenGallery();
    else if(focus_ == Focus::Shots) {
        if((k & key::Right) && shot_at_ < Shots() - 1) ++shot_at_;
        else if((k & key::Left) && shot_at_ > 0) --shot_at_;
        else if(k & key::Left) { focus_ = Focus::Action; FixFocus(); }
    }
    else if((k & key::Down) && focus_ == Focus::Action && HasAddOns()) focus_ = FirstAddOn();
    else if((k & key::Up) && focus_ != Focus::Action && GetAction().what != Action::None) focus_ = Focus::Action;
    else if((k & key::Left) && focus_ == Focus::Updates && dlc_count_ > 0) focus_ = Focus::Dlcs;
    else if((k & key::Right) && focus_ == Focus::Dlcs && update_count_ > 0) focus_ = Focus::Updates;
    else if((k & key::Right) && Shots() > 0) { focus_ = Focus::Shots; shot_at_ = 0; }
}

void DetailsTab::OnTap(s32 x, s32 y) {
    if(gallery_) {
        if(!kGallery.Has(x, y) || kCloseGallery.Has(x, y)) CloseGallery();
        else if(screenshots_.size() > 1 && kPreviousShot.Has(x, y)) MoveShot(-1);
        else if(screenshots_.size() > 1 && kNextShot.Has(x, y)) MoveShot(1);
        return;
    }
    if(!pickers_.empty()) {
        if(!PickPanel().Has(x, y)) { ClosePicker(); return; }
        for(s32 i = 0; i < PickRows(); ++i) {
            if(!PickRow(i).Has(x, y)) continue;
            auto &picker = pickers_.back();
            picker.selected = picker.top + i;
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
    // Around those two there is nothing else to touch.
    const auto near = [&](const Box &b) { return Box{b.x - 12, b.y - 12, b.w + 24, b.h + 24}.Has(x, y); };
    if(near(kBack) && x < (kBack.x + kBack.w + kGalleryButton.x) / 2) sv_.shell->CloseDetails();
    else if(near(kGalleryButton) && !screenshots_.empty()) OpenGallery();
    else if(kAction.Has(x, y) && GetAction().what != Action::None) { focus_ = Focus::Action; Act(); }
    else if(AddOnBox(Focus::Dlcs).Has(x, y)) { focus_ = Focus::Dlcs; ActivateFocus(); }
    else if(AddOnBox(Focus::Updates).Has(x, y)) { focus_ = Focus::Updates; ActivateFocus(); }
    else {
        for(s32 i = 0; i < Shots(); ++i) if(ShotBox(i).Has(x, y)) { focus_ = Focus::Shots; shot_at_ = i; OpenGallery(i); return; }
        if(cut_ && x >= kTextX && y >= kCover.y && y < TextEnd()) { reading_ = true; page_ = 0; }
    }
}

void DetailsTab::OnDrag(s32 dx, s32 dy) {
    if(gallery_) MoveShot(dx);
    else if(reading_) TurnPage(dy);
    else if(!pickers_.empty() && dy != 0) MovePick(dy);
}

Hints DetailsTab::GetHints() const {
    Hints h;
    const Action a = GetAction();
    if(focus_ == Focus::Shots) h.push_back({glyph::A, tr("hints.open")});
    else if(focus_ != Focus::Action) h.push_back({glyph::A, tr(focus_ == Focus::Dlcs ? "details.dlcs" : "details.updates")});
    else if(a.what != Action::None) h.push_back({glyph::A, a.what == Action::SeeDownloads ? tr("nav.downloads") : a.label});
    if(!screenshots_.empty()) h.push_back({glyph::X, tr("details.screenshots")});
    if(cut_) h.push_back({glyph::Y, tr("hints.read")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

std::vector<std::pair<std::string, std::string>> DetailsTab::Facts(const Services &sv, const Entry &e, const Entry &shown) {
    std::string from;
    for(const auto &o : shown.options) {
        const std::string name = sv.catalog->CatalogName(o->source, o->catalog);
        if((", " + from + ", ").find(", " + name + ", ") == std::string::npos) from += (from.empty() ? "" : ", ") + name;
    }
    std::string version = OfOptions(shown, [](const Entry &o) { return VersionText(o.version); });
    if(const Title *title = sv.updates->Installed(e)) {
        const std::string here = VersionText(title->entry->version);
        if(!here.empty()) version = version.empty() ? here : trf("details.version_here", {version, here});
    }
    const std::pair<const char *, std::string> all[] = {
        {"list.genre", shown.genre}, {"details.publisher", shown.publisher}, {"details.origin", shown.ported_from},
        {"list.region", shown.region}, {"details.release", FormatDate(shown.release_date)}, {"details.version", version},
        {"details.size", OfOptions(shown, SizeText)},
        {"details.format", OfOptions(shown, [](const Entry &o) { return Upper(o.format); })}, {"details.catalogs", from}};
    std::vector<std::pair<std::string, std::string>> out;
    for(const auto &[label, value] : all) if(!value.empty()) out.push_back({tr(label), value});
    return out;
}

DetailsTab::RowText DetailsTab::TextOf(const Services &sv, const Entry &e, const Row &row, Choice kind) {
    const Entry &o = *row.file;
    const TransferRef t = TransferFor(sv, row);
    std::string state;
    if(t) switch(t->state) {
        case Transfer::State::Waiting: state = tr("badge.queued"); break;
        case Transfer::State::Active:  state = PercentText(*t); break;
        case Transfer::State::Done:    state = tr(t->Installed() ? "badge.installed" : "badge.downloaded"); break;
        case Transfer::State::Failed:  state = tr("state.retry"); break;
        default: break;
    }
    else if(kind == Choice::Updates && IsHere(sv, e, o)) state = tr("badge.installed");
    const std::string store = sv.catalog->CatalogName(o.source, o.catalog);
    return {kind == Choice::Sources ? store : o.name, JoinDot({state, o.size ? SizeText(o) : tr("list.unknown")}),
            JoinDot({trf("pick.region", {o.region.empty() ? tr("list.unknown") : o.region}), o.version.empty() || !VersionText(o.version).empty() ? trf("pick.version", {o.version.empty() ? tr("list.unknown") : o.version}) : "",
                     Upper(o.format), kind == Choice::Editions ? store : ""}), Locked(t)};
}

void DetailsTab::Draw(Canvas &c) {
    const Entry &e = Presentation();
    DrawPill(c, kBack, std::string(glyph::B) + "  " + tr("hints.back"));
    if(!screenshots_.empty()) DrawPill(c, kGalleryButton, std::string(glyph::X) + "  " + tr("details.screenshots"));
    {
        const float in = motion::EaseOut(motion::Progress(opened_, 0.55));
        const Canvas::Layer grow(c, in, 0, 0, 0.9f + 0.1f * in, kCover.x + kCover.w / 2, kCover.y + kCover.h / 2);
        c.Shadow(kCover.x, kCover.y, kCover.w, kCover.h, 20, 40, 0.6f);
        DrawCover(c, *sv_.covers, e, kCover, 20, CoverStore::Size::Large);
        c.Glare(kCover.x, kCover.y, kCover.w, kCover.h, 20, motion::Now() - opened_ - 0.15);
    }

    const Action a = GetAction();
    const bool add_ons = HasAddOns();
    s32 dest_y = add_ons ? 876 : 796;
    const bool on_action = focus_ == Focus::Action && a.what != Action::None && !HasOverlay();
    if(a.going) DrawProgressButton(c, kAction, *a.going, on_action);
    else DrawButton(c, kAction, a.label, a.style, on_action);
    for(const Focus which : {Focus::Dlcs, Focus::Updates})
        if(const Box b = AddOnBox(which); b.w > 0) DrawButton(c, b, AddOnLabel(which), ButtonStyle::Secondary, focus_ == which && !HasOverlay());
    const TransferRef now = sv_.queue->Find(e);
    const std::string notices = now && now->state == Transfer::State::Active ? NoticesText(*now) : "";
    const bool failed = now && now->state == Transfer::State::Failed;
    // With those buttons there is room for the target or for the three lines of a warning.
    if(add_ons && (failed || !notices.empty())) dest_y -= 37;
    else c.TextFit(48, dest_y, 480, trf("details.dest", {Target().is_installable ? TargetName(ToNand()) : DestinationName(false)}), kSmall, kText2);
    if(failed) {
        c.TextWrap(48, dest_y + 37, 480, 3, ProblemText(now->problem) + ". " + ProblemHelp(now->problem), kSmall, kErr);
    } else if(!notices.empty()) {
        c.TextWrap(48, dest_y + 37, 480, 3, Sentence(notices), kSmall, kWarn);
    } else if(space_.ok) {
        c.TextFit(48, dest_y + 37, 480, trf("details.free", {pinx::app::HumanSize(space_.free)}), kSmall, kText2);
        std::uint64_t need = e.size;  // of the smallest option
        for(const auto &o : e.options) if(o->size) need = std::min(need, o->size);
        if(need > space_.free && a.what == Action::Queue)
            c.TextWrap(48, dest_y + 74, 480, 2, tr("details.low_space"), kSmall, kWarn);
    }

    { const Canvas::Layer rise = Rise(c, opened_, 1); c.Text(kTextX, 184, KindName(e.source), kSmall, kText2); }
    s32 y = 224;
    const s32 title_w = TextW() - (e.score ? kScoreW + 16 : 0);
    const bool title_cut = c.Wrap(e.name, kHuge, title_w, 2).cut;
    { const Canvas::Layer rise = Rise(c, opened_, 2); y += 76 * c.TextWrap(kTextX, y, title_w, 2, e.name, kHuge, kText) + 16; }
    if(e.score) {
        const Canvas::Layer rise = Rise(c, opened_, 2);
        c.TextRight(Right(), 231, ScoreText(e), kTitle, kText);
        c.TextRight(Right(), 289, tr("details.score"), kSmall, kText2);
        if(!e.score_platform.empty()) c.TextRight(Right(), 326, c.Fit(e.score_platform, kSmall, kScoreW), kSmall, kText3);
        y = std::max(y, e.score_platform.empty() ? 342 : 379);
    }

    s32 n = 0;
    for(const auto &[label, value] : Facts(sv_, *entry_, e)) {
        const Canvas::Layer rise = Rise(c, opened_, 3 + n / 2);
        const s32 x = n % 2 ? kTextX + TextW() / 2 + 8 : kTextX, fy = y + n / 2 * 44;
        c.TextFit(x, fy, 210, label, kSmall, kText3);
        c.TextFit(x + 220, fy, TextW() / 2 - 248, value, kSmall, kText);
        ++n;
    }
    y += (n + 1) / 2 * 44 + 24;

    const auto [notes_name, notes] = Notes();
    s32 notes_h = notes.empty() ? 0 : 20 + 37 * 4;
    const bool with_notes = notes_h > 0 && (Shots() == 0 || TextEnd() - y - notes_h >= 41 * 2);  // else only in the reader
    if(!with_notes) notes_h = 0;
    const std::size_t lines = static_cast<std::size_t>(std::max(1, (TextEnd() - y - notes_h) / 41));
    const std::string &desc = e.description.empty() ? tr("details.no_description") : e.description;
    cut_ = title_cut || (!notes.empty() && !with_notes) || c.Wrap(desc, kBody, TextW(), lines).cut;
    DrawShots(c);
    const Canvas::Layer rise = Rise(c, opened_, 7);
    y += 41 * c.TextWrap(kTextX, y, TextW(), lines, desc, kBody, e.description.empty() ? kText2 : kText);
    if(with_notes) {
        y += 20;
        c.Text(kTextX, y, tr(notes_name), kSmall, kText3);
        cut_ = cut_ || c.Wrap(notes, kSmall, TextW(), 3).cut;
        c.TextWrap(kTextX, y + 37, TextW(), 3, notes, kSmall, kText2);
    }
}

void DetailsTab::DrawShots(Canvas &c) {
    if(Shots() == 0) return;
    constexpr auto size = CoverStore::Size::Shot;
    // They wait for the cover, which is what the screen is about.
    const std::string &cover = Presentation().icon_url;
    const bool now = cover.empty() || sv_.covers->Ready(cover, CoverStore::Size::Large) || sv_.covers->Missed(cover, CoverStore::Size::Large);
    const Canvas::Layer rise = Rise(c, opened_, 8);
    for(s32 i = 0; i < Shots(); ++i) {
        const Box b = ShotBox(i);
        const auto &url = screenshots_[static_cast<std::size_t>(i)];
        const bool on = focus_ == Focus::Shots && i == shot_at_ && !HasOverlay();
        SDL_Texture *tex = now ? sv_.covers->Get(url, size) : nullptr;
        const float fade = sv_.covers->Fade(url, size);
        if(sv_.covers->Missed(url, size)) {
            c.RoundRect(b.x, b.y, b.w, b.h, 14, kRaised);
            c.TextCenter(b.x + 12, b.y, b.w - 24, b.h, c.Fit(tr("details.screenshot_unavailable"), kSmall, b.w - 24), kSmall, kText2);
        } else if(fade < 1) c.Skeleton(b.x, b.y, b.w, b.h, 14);
        if(tex) c.Image(tex, b.x, b.y, b.w, b.h, 14, fade);
        const std::uint64_t id = 0x7200000000000000ULL + static_cast<std::uint64_t>(i);
        c.Hot(id, on);
        if(!on) continue;
        c.Glare(b.x, b.y, b.w, b.h, 14, c.HotAge(id));
        c.Focus(b.x, b.y, b.w, b.h, 14);
    }
}

void DetailsTab::DrawPicker(Canvas &c) {
    const Box p = PickPanel();
    const auto &picker = pickers_.back();
    const bool sources = picker.kind == Choice::Sources;
    c.Shadow(p.x, p.y, p.w, p.h, 24, 48, 0.6f);
    c.Glass(p.x, p.y, p.w, p.h, 24);
    const char *title = sources ? "pick.title" : picker.kind == Choice::Editions ? "pick.edition" :
                        picker.kind == Choice::Dlcs ? "details.dlcs" : "details.updates";
    c.TextFit(408, p.y + 32, 1104, tr(title), kTitle, kText);

    const s32 n = static_cast<s32>(picker.rows.size());
    if(n == 0) {
        const Box b = PickRow(0);
        const char *empty = LoadingContent() ? "browse.loading" : picker.kind == Choice::Dlcs ? "details.no_dlcs" :
                            picker.kind == Choice::Updates ? "details.no_updates" : "details.game_unavailable";
        c.RoundRect(b.x, b.y, b.w, b.h, 16, kRaised);
        c.TextCenter(b.x, b.y, b.w, b.h, tr(empty), kBody, kText2);
    }
    for(s32 i = 0; i < PickRows(); ++i) {
        const s32 at = picker.top + i;
        const auto &row = picker.rows[at];
        const Entry &o = *row.file;
        const Box b = PickRow(i);
        const auto [name, tail, info, locked] = TextOf(sv_, *entry_, row, picker.kind);
        const auto color = locked ? kText2 : kText;
        DrawTile(c, b, 16, at == picker.selected);
        const s32 right = c.TextRight(b.x + 1080, b.y + 8, c.Fit(tail, kSmall, 410), kSmall, color);
        c.TextFit(b.x + 24, b.y + 8, std::min(648, 1032 - right), name, kBody, color);
        c.TextFit(b.x + 24, b.y + 50, sources ? 805 : 1056, info, kSmall, kText2);
        if(sources) c.TextRight(b.x + 1080, b.y + 50, c.Fit(Unescape(o.filename), kSmall, 240), kSmall, kText2);
    }

    const s32 y = p.y + p.h - 60;
    const Entry &o = Target();
    const bool low = space_.ok && o.size > space_.free;
    const std::string left = n == 0 ? "" : low ? tr("details.low_space")
        : JoinDot({trf("details.dest", {Target().is_installable ? TargetName(ToNand()) : DestinationName(false)}),
                   space_.ok ? trf("details.free", {pinx::app::HumanSize(space_.free)}) : ""});
    std::string hints = std::string(glyph::B) + " " + tr("hints.back");
    if(n > 0) hints = std::string(glyph::A) + " " + tr("pick.choose") + "    " + hints;
    if(n > 1) hints = std::to_string(picker.selected + 1) + "/" + std::to_string(n) + "    " + hints;
    const s32 w = c.TextRight(1512, y, hints, kSmall, kText2);
    c.TextFit(408, y, 1104 - w - 32, left, kSmall, low ? kWarn : kText2);
}

std::string DetailsTab::FullText() const {
    std::string t = Presentation().description;
    for(const auto &[name, text] : {std::pair<const char *, const std::string &>{"details.changes", entry_->changes}, {"details.notes", entry_->notes}})
        if(!text.empty()) t += (t.empty() ? "" : "\n\n") + tr(name) + "\n" + text;
    return t;
}

void DetailsTab::DrawGallery(Canvas &c) {
    const Box &p = kGallery, &b = kScreenshot;
    c.Shadow(p.x, p.y, p.w, p.h, 24, 48, 0.6f);
    c.Glass(p.x, p.y, p.w, p.h, 24);
    c.TextFit(288, 122, 1300, tr("details.screenshots"), kTitle, kText);
    c.RoundRect(b.x, b.y, b.w, b.h, 16, kRaised);
    const auto &url = screenshots_[shot_];
    constexpr auto size = CoverStore::Size::Screenshot;
    if(SDL_Texture *tex = sv_.covers->Get(url, size)) {
        s32 w = 0, h = 0;
        if(SDL_QueryTexture(tex, nullptr, nullptr, &w, &h) == 0 && w > 0 && h > 0)
            c.Image(tex, b.x + (b.w - w) / 2, b.y + (b.h - h) / 2, w, h, 16, sv_.covers->Fade(url, size));
    } else {
        const auto &text = tr(sv_.covers->Failed(url, size) ? "details.screenshot_unavailable" : "details.screenshot_loading");
        c.TextCenter(b.x, b.y, b.w, b.h, text, kBody, kText2);
    }
    c.Focus(b.x, b.y, b.w, b.h, 16);
    if(screenshots_.size() > 1) {
        DrawButton(c, kPreviousShot, kLeftArrow, shot_ > 0 ? ButtonStyle::Secondary : ButtonStyle::Disabled, false);
        DrawButton(c, kNextShot, kRightArrow, shot_ + 1 < static_cast<s32>(screenshots_.size()) ? ButtonStyle::Secondary : ButtonStyle::Disabled, false);
        c.Text(288, 866, std::to_string(shot_ + 1) + "/" + std::to_string(screenshots_.size()), kSmall, kText2);
        c.TextRight(1424, 905, std::string(kLeftArrow) + kRightArrow + " " + tr("details.screenshot_change"), kSmall, kText2);
    }
    c.TextFit(384, 866, 980, ShotsFrom(url, screenshots_online_), kSmall, kText2);
    DrawPill(c, kCloseGallery, std::string(glyph::B) + "  " + tr("hints.close"));
}

void DetailsTab::DrawOverlay(Canvas &c) {
    const float t = c.Enter();
    const Canvas::Layer pop(c, t, 0, (1 - t) * 30, 0.95f + 0.05f * t, 960, 540);
    if(!pickers_.empty()) { DrawPicker(c); return; }
    if(gallery_) { DrawGallery(c); return; }
    c.Shadow(kReader.x, kReader.y, kReader.w, kReader.h, 24, 48, 0.6f);
    c.Glass(kReader.x, kReader.y, kReader.w, kReader.h, 24);
    c.TextFit(408, 92, 1104, Presentation().name, kTitle, kText);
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
