#include <ui/SettingsTab.hpp>

#include <fstream>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <install/NcmWrapper.hpp>
#include <net/HttpClient.hpp>
#include <ui/UpdateStore.hpp>
#include <ui/WebPanel.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

namespace {

// What the store says, as it fits in a row.
std::string OneLine(std::string s) {
    s.resize(std::min(s.find_first_of("\r\n"), s.size()));
    return s;
}

// The console offers its two memories; an emulator, only the games folder.
bool CanChoose() {
#ifdef PNX_TEST_INPUT
    if(std::ifstream("sdmc:/switch/NewBrew/teste_alvos.txt").good()) return true;
#endif
    return pinx::install::CanInstall();
}

// Full for the one in use.
void DrawRing(Canvas &c, s32 x, s32 y, bool on) {
    c.RoundRect(x, y, 40, 40, 20, on ? kText : kText3);
    if(on) c.DrawIcon(Icon::Check, x + 4, y + 4, 32, kOnLight);
    else c.RoundRect(x + 3, y + 3, 34, 34, 17, kRaised);
}

std::string ListTitle(Source s) { return tr(std::string("settings.") + SourceKey(s) + "_catalog"); }

}

void SettingsTab::Save() {
    if(!sv_.config->Save()) sv_.shell->Toast(tr("settings.save_failed"));
}

void SettingsTab::OnEnter() {
    // What was typed waits: the shoulder buttons and the tabs leave without asking.
    if(!draft_ || !Changed()) { draft_.reset(); list_.reset(); }
    ask_.Close();
    removing_ = inside_ = false;
    shown_at_ = panel_at_ = motion::Now();
    for(const bool nand : {false, true}) space_[nand] = ReadSpace(nand);
}

// ---- Sections -------------------------------------------------------------------

void SettingsTab::SelectSection(s32 i) {
    i = std::clamp<s32>(i, 0, SectionCount - 1);
    if(i == section_) return;
    section_  = i;
    // The button, which is what most come for, and the one in use.
    option_   = i == Update ? kUpdateOption : i == Themes && sv_.config->side_menu ? 1 : 0;
    inside_   = false;
    panel_at_ = motion::Now();
}

void SettingsTab::SetLanguage(const std::string &lang) {
    if(sv_.config->language == lang) return;
    sv_.config->language = lang;
    sv_.shell->LanguageChanged();
    Save();
}

void SettingsTab::AskWhichTab() {
    ask_.Ask(tr("settings.which_tab"), tr("settings.which_tab_text"), {TabName(Source::Games), TabName(Source::Ports), TabName(Source::Homebrew), tr("hints.cancel")}, [this](s32 i) {
        OpenList(kSources[static_cast<std::size_t>(i)]);
        SelectItem(Items() - 1);
        OpenForm(item_);
    });
}

std::vector<SettingsTab::Option> SettingsTab::Options() {
    using Kind = Option::Kind;
    auto &cfg = *sv_.config;
    std::vector<Option> out;
    if(section_ == Stores) {
        for(const Source s : kSources) {
            const Said now = Situation(s);
            out.push_back({Kind::Link, ListTitle(s), Summary(s), now.text, false, [this, s] { OpenList(s); }, now.tone});
        }
        out.push_back({Kind::Link, tr("settings.add_catalog"), tr("settings.add_help"), "", false, [this] { AskWhichTab(); }});
    } else if(section_ == Downloads) {
        const auto free = [&](bool nand) { return space_[nand].ok ? trf("details.free", {pinx::app::HumanSize(space_[nand].free)}) : std::string(); };
        if(CanChoose()) {
            for(const bool nand : {false, true})
                out.push_back({Kind::Choice, tr(nand ? "settings.nand" : "settings.sd_card"), tr(nand ? "settings.nand_help" : "settings.sd_help"), free(nand), cfg.install_to_nand == nand,
                               [this, nand] { sv_.config->install_to_nand = nand; Save(); }});
        } else {
            out.push_back({Kind::Choice, TargetName(false), tr("settings.games_folder_help"), free(false), true, {}});
        }
        out.push_back({Kind::Switch, tr("settings.delete_after"), tr("settings.delete_after_help"), "", cfg.delete_after_install,
                       [this] { sv_.config->delete_after_install = !sv_.config->delete_after_install; Save(); }});
        out.push_back({Kind::Switch, tr("settings.several"), tr("settings.several_help"), "", cfg.several_connections, [this] {
            sv_.config->several_connections = !sv_.config->several_connections;
            pinx::net::SetSeveralConnections(sv_.config->several_connections);
            Save();
        }});
        // Only while there is something to undo.
        if(const std::size_t n = cfg.ignored_updates.size(); n > 0)
            out.push_back({Kind::Link, tr("settings.ignored"), tr("settings.ignored_help"), std::to_string(n), false, [this] {
                sv_.shell->Toast(tr(sv_.updates->ForgetIgnored() ? "settings.ignored_back" : "settings.save_failed"));
                option_ = std::max(0, option_ - 1);
            }});
    } else if(section_ == Themes) {
        for(const bool side : {false, true})
            out.push_back({Kind::Choice, tr(side ? "settings.menu_side" : "settings.menu_titles"), tr(side ? "settings.menu_side_help" : "settings.menu_titles_help"), "", cfg.side_menu == side,
                           [this, side] { sv_.config->side_menu = side; Save(); }});
    } else if(section_ == Update) {
        out.push_back({Kind::Switch, tr("update.auto"), tr("update.auto_help"), "", cfg.auto_update,
                       [this] { sv_.config->auto_update = !sv_.config->auto_update; Save(); }});
        // MainLayout sees the change and looks again.
        out.push_back({Kind::Switch, tr("update.beta"), tr("update.beta_help"), "", cfg.beta_updates,
                       [this] { sv_.config->beta_updates = !sv_.config->beta_updates; Save(); }});
    } else if(section_ == Web) {
        out.push_back({Kind::Switch, tr("webset.on"), tr("webset.on_help"), cfg.web && sv_.web->Used() ? tr("webset.used") : "", cfg.web, [this] {
            sv_.config->web = !sv_.config->web;
            sv_.web->Follow();
            Save();
        }});
        if(cfg.web) out.push_back({Kind::Link, tr("webset.new_pin"), tr("webset.new_pin_help"), "", false, [this] {
            sv_.web->NewPin();
            sv_.web->Follow();
            Save();
            sv_.shell->Toast(tr("webset.new_pin_done"));
        }});
        // Without a network there is nothing to keep on, and it would light up again.
        if(cfg.web && sv_.web->Reachable()) out.push_back({Kind::Button, tr("dl.screen_off"), "", "", false, [this] { sv_.shell->TurnScreenOff(); }});
    } else if(section_ == Language) {
        for(const auto &[lang, text] : {std::pair<std::string, std::string>{"pt-BR", "settings.lang_ptbr"}, {"en-US", "settings.lang_en"}, {"es", "settings.lang_es"}})
            out.push_back({Kind::Choice, tr(text), tr(text + "_help"), "", cfg.language == lang, [this, l = lang] { SetLanguage(l); }});
    }
    return out;
}

void SettingsTab::Act() {
    if(OnUpdateButton()) { ActUpdate(); return; }
    const auto all = Options();
    if(option_ < static_cast<s32>(all.size()) && all[option_].act) all[option_].act();
}

// ---- Update ---------------------------------------------------------------------

void SettingsTab::ActUpdate() {
    const auto u = sv_.updater->Get();
    switch(u.state) {
        case Updater::State::Checking:    break;
        case Updater::State::Available:   sv_.updater->Download(); break;
        case Updater::State::Downloading: sv_.updater->Cancel(); break;
        case Updater::State::Ready:       sv_.shell->ApplyUpdate(); break;
        case Updater::State::Failed:      if(u.version.empty()) sv_.updater->Check(sv_.config->beta_updates); else sv_.updater->Download(); break;
        default:                          sv_.updater->Check(sv_.config->beta_updates); break;
    }
}

void SettingsTab::OpenUpdate() {
    if(draft_ && Changed()) { LeaveForm(); return; }  // what was typed is not lost
    draft_.reset();
    const bool there = !list_ && inside_ && OnUpdateButton();
    list_.reset();
    SelectSection(Update);
    option_ = kUpdateOption;
    inside_ = true;
    const auto state = sv_.updater->GetState();
    if(state == Updater::State::Available || state == Updater::State::Failed || (state == Updater::State::Ready && there)) ActUpdate();
}

void SettingsTab::ShowStores(Source s) {
    if(draft_ && Changed()) return;  // what was typed is not lost: its form is what opens
    draft_.reset();
    SelectSection(Stores);
    option_ = static_cast<s32>(s);
    inside_ = true;
    OpenList(s);
}

Said SettingsTab::UpdateStatus(const Updater::Snapshot &u) {
    using State = Updater::State;
    switch(u.state) {
        case State::Latest:      return {Said::Tone::Plain, trf("update.latest", {APP_VERSION})};
        case State::Available:   return {Said::Tone::Plain, trf("update.available", {u.version, APP_VERSION})};
        case State::Downloading: return {Said::Tone::Plain, trf("update.downloading", {u.version})};
        case State::Ready:       return {Said::Tone::Plain, trf("update.ready", {u.version})};
        case State::Failed: {
            static constexpr const char *kWhy[] = {"update.answer", "update.network", "update.certificate", "update.answer", "update.space", "update.damaged", "update.file"};
            return {Said::Tone::Bad, tr(kWhy[static_cast<s32>(u.problem)])};
        }
        default:                 return {Said::Tone::Plain, trf("update.current", {APP_VERSION})};
    }
}

std::string SettingsTab::UpdateLabel(const Updater::Snapshot &u) {
    switch(u.state) {
        case Updater::State::Checking:    return tr("update.checking");
        case Updater::State::Available:   return trf("update.download", {u.version});
        case Updater::State::Downloading: return tr("hints.cancel");
        case Updater::State::Ready:       return tr("update.apply");
        case Updater::State::Failed:      return tr("update.retry");
        default:                          return tr("update.check");
    }
}

const std::string &SettingsTab::Notes(const Updater::Snapshot &u) {
    if(notes_of_ != u.version) { notes_of_ = u.version; notes_ = NotesText(u.notes); }
    return notes_;
}

std::string SettingsTab::NotesText(const std::string &notes) {
    std::string out;
    bool gap = true;
    for(std::size_t i = 0; i < notes.size();) {
        std::size_t end = std::min(notes.find('\n', i), notes.size());
        std::string line;
        for(std::size_t k = std::min(notes.find_first_not_of("#> \t", i), end); k < end; ++k)
            if(const char ch = notes[k]; ch != '*' && ch != '`' && ch != '\r') line += ch;
        if(line.rfind("- ", 0) == 0) line.replace(0, 1, "\xE2\x80\xA2");
        i = end + 1;
        if(line.rfind("[!", 0) == 0) continue;  // "[!WARNING]"
        // "[text](address)" is only the text.
        for(std::size_t m = 0; (m = line.find("](", m)) != std::string::npos;) {
            const auto open = line.rfind('[', m), close = line.find(')', m);
            if(open == std::string::npos || close == std::string::npos) { ++m; continue; }
            line.replace(open, close + 1 - open, line.substr(open + 1, m - open - 1));
            m = open;
        }
        if(line.empty()) { gap = true; continue; }
        // The lines of a paragraph are one; a heading or an item starts another.
        if(!out.empty()) out += gap || line.rfind("\xE2\x80\xA2", 0) == 0 ? "\n" : " ";
        out += line;
        gap = false;
    }
    return out;
}

// ---- List of catalogs -----------------------------------------------------------

void SettingsTab::OpenList(Source s) {
    list_ = s;
    item_ = top_ = 0;
    shown_at_ = motion::Now();
    sv_.catalog->RetryFailed(s);
}

void SettingsTab::SelectItem(s32 i) {
    item_ = std::clamp(i, 0, Items() - 1);
    top_  = std::clamp(top_, std::max(0, item_ - kListRows + 1), item_);
}

void SettingsTab::ActivateItem() {
    OpenForm(item_);
}

void SettingsTab::AskOptions() {
    const auto &s = Sources()[item_];
    ask_.Ask(sv_.catalog->CatalogName(*list_, s.url), s.url, {tr("hints.rename"), tr("hints.remove"), tr("hints.cancel")},
             [this](s32 i) { if(i == 0) Rename(); else AskRemove(); });
}

void SettingsTab::Rename() {
    auto &s = Sources()[item_];
    const auto text = AskText(tr("settings.catalog_name"), sv_.catalog->CatalogName(*list_, s.url), 40);
    if(!text || *text == sv_.catalog->CatalogName(*list_, s.url)) return;
    s.name = *text;  // empty goes back to the host
    Save();
}

void SettingsTab::Move(s32 d) {
    if(!IsSource(item_) || !IsSource(item_ + d)) return;
    auto &list = Sources();
    std::swap(list[item_], list[item_ + d]);
    SelectItem(item_ + d);
    Save();
    sv_.catalog->Reorder(*list_);
}

void SettingsTab::Remove() {
    removing_ = false;
    Sources().erase(Sources().begin() + item_);
    Save();
    sv_.catalog->Reload(*list_);
    SelectItem(item_);
}

void SettingsTab::StoresChanged() {
    if(!list_) return;
    if(!draft_) ask_.Close();  // it was about a row that may be another store now
    removing_ = false;
    if(draft_ && editing_ >= 0) {
        const auto &list = Sources();
        const auto it = std::find_if(list.begin(), list.end(), [&](const auto &c) { return c.url == original_.url; });
        // Gone from there: what was typed here is saved as a new one.
        editing_ = it == list.end() ? -1 : static_cast<s32>(it - list.begin());
        // Nothing was typed, and what the form shows is no longer so.
        if(!Changed() && (editing_ < 0 || *it != original_)) CloseForm();
    }
    SelectItem(item_);
}

// ---- Form of a store ------------------------------------------------------------

void SettingsTab::OpenForm(s32 i) {
    const bool add = !IsSource(i);
    editing_ = add ? -1 : i;
    draft_   = add ? pinx::app::CatalogSource{} : Sources()[editing_];
    original_ = *draft_;
    address_ = pinx::app::SplitAddress(draft_->url);
    field_   = Host;
    shown_at_ = motion::Now();
}

void SettingsTab::TypeAddress(const std::string &text) {
    if(const char *why = pinx::app::TypeAddress(address_, *draft_, text)) sv_.shell->Toast(tr(why));
}

void SettingsTab::EditField(s32 f) {
    auto &d = *draft_;
    switch(f) {
        case Enabled: d.enabled = !d.enabled; return;
        case Title:    if(const auto text = AskText(tr("settings.catalog_name"), d.name, 40)) d.name = *text; return;
        case User:     if(const auto text = AskText(tr("settings.user"), d.username, 100)) d.username = *text; return;
        case Password: if(const auto text = AskText(tr("settings.password"), d.password, 100, true)) d.password = *text; return;
        case Protocol: address_.protocol = address_.protocol == "https" ? "http" : "https"; break;
        case Host: {
            const auto text = AskText(tr("settings.host"), address_.host, 500);
            if(!text) return;
            TypeAddress(*text);
            break;
        }
        case Port: {
            const auto text = AskText(tr("settings.port"), address_.port, 5);
            if(!text) return;
            const std::string &port = *text;
            if(!port.empty() && !pinx::app::ValidPort(port)) { sv_.shell->Toast(tr("settings.bad_port")); return; }
            address_.port = port;
            break;
        }
        case Path: {
            const auto text = AskText(tr("settings.path"), address_.path, 500);
            if(!text) return;
            const std::string &path = *text;
            if(path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) TypeAddress(path);
            else address_.path = path.rfind('/', 0) == 0 ? path : "/" + path;
            break;
        }
        default: return;
    }
    d.url = pinx::app::JoinAddress(address_);
}

void SettingsTab::SaveForm() {
    auto &sources = Sources();
    if(const char *why = pinx::app::StoreProblem(address_, sources, editing_)) {
        if(address_.host.empty()) field_ = Host;
        sv_.shell->Toast(tr(why));
        return;
    }
    const auto old = editing_ < 0 ? pinx::app::CatalogSource{} : sources[editing_];
    const bool reload = draft_->url != old.url || draft_->username != old.username || draft_->password != old.password || draft_->enabled != old.enabled;
    if(editing_ < 0) {
        sources.push_back(*draft_);
        SelectItem(Items() - 2);
    } else {
        sources[editing_] = *draft_;
    }
    CloseForm();
    Save();
    if(reload) sv_.catalog->Reload(*list_);
}

void SettingsTab::LeaveForm() {
    if(!Changed()) { CloseForm(); return; }
    ask_.Ask(tr("settings.unsaved_title"), tr("settings.unsaved_text"),
             {tr("settings.save"), tr("settings.discard"), tr("settings.keep_editing")},
             [this](s32 i) { if(i == 0) SaveForm(); else CloseForm(); });
}

// ---- Input ----------------------------------------------------------------------

void SettingsTab::OnButton(u64 k) {
    if(ask_.Open()) { ask_.OnButton(k); return; }
    if(removing_) {
        if(k & (key::Left | key::Right)) remove_yes_ = (k & key::Left) != 0;
        else if(k & key::B) removing_ = false;
        else if(k & key::A) { if(remove_yes_) Remove(); else removing_ = false; }
        return;
    }
    if(draft_) {
        if(k & key::B) LeaveForm();
        else if(k & key::X) SaveForm();
        else if((k & key::A) || ((k & (key::Left | key::Right)) && (field_ == Protocol || field_ == Enabled))) EditField(field_);
        else if((k & key::Up) && field_ > 0) --field_;
        else if((k & key::Down) && field_ < FieldCount - 1) ++field_;
        return;
    }
    if(list_) {
        if(k & key::B) { list_.reset(); shown_at_ = motion::Now(); }
        else if(k & key::A) ActivateItem();
        else if((k & key::Y) && IsSource(item_)) AskOptions();
        else if(k & (key::ZL | key::ZR)) Move(k & key::ZL ? -1 : 1);
        else if(k & key::Up) SelectItem(item_ - 1);
        else if(k & key::Down) SelectItem(item_ + 1);
        return;
    }
    if(!inside_) {
        if(k & key::B) sv_.shell->GoTo(Tab::Discover);
        else if(k & (key::A | key::Right)) inside_ = HasOptions();
        else if(k & key::Up) SelectSection(section_ - 1);
        else if(k & key::Down) SelectSection(section_ + 1);
        return;
    }
    if((k & key::Left) && section_ == Themes && option_ > 0) --option_;
    else if(k & (key::B | key::Left)) inside_ = false;
    else if(k & key::A) Act();
    else if(section_ == Themes) { if((k & key::Right) && option_ < Focusable() - 1) ++option_; }
    else if((k & key::Up) && option_ > 0) --option_;
    else if((k & key::Down) && option_ < Focusable() - 1) ++option_;
}

void SettingsTab::OnTap(s32 x, s32 y) {
    if(ask_.Open()) { ask_.OnTap(x, y); return; }
    if(removing_) {
        if(kYes.Has(x, y)) Remove();
        else if(kNo.Has(x, y) || !kDialog.Has(x, y)) removing_ = false;
        return;
    }
    if(draft_) {
        if(SaveBox().Has(x, y)) { SaveForm(); return; }
        for(s32 i = 0; i < FieldCount; ++i) {
            if(!FieldBox(i).Has(x, y)) continue;
            field_ = i;
            EditField(i);
            return;
        }
        return;
    }
    if(list_) {
        for(s32 r = 0; r < kListRows && top_ + r < Items(); ++r) {
            if(!RowBox(r).Has(x, y)) continue;
            SelectItem(top_ + r);
            if(IsSource(item_) && OptionsBox(r).Has(x, y)) AskOptions();
            else ActivateItem();
            return;
        }
        return;
    }
    for(s32 i = 0; i < SectionCount; ++i) if(SectionBox(i).Has(x, y)) { SelectSection(i); inside_ = false; return; }
    if(section_ == Update && kUpdateButton.Has(x, y)) { inside_ = true; option_ = kUpdateOption; Act(); return; }
    const s32 n = static_cast<s32>(Options().size());
    for(s32 i = 0; i < n; ++i) {
        if(!OptionBox(i).Has(x, y)) continue;
        inside_ = true;
        option_ = i;
        Act();
        return;
    }
}

void SettingsTab::OnDrag(s32, s32 dy) {
    if(list_ && !draft_ && !removing_ && dy != 0) SelectItem(item_ + dy);
}

Hints SettingsTab::GetHints() const {
    Hints h;
    if(draft_) {
        h.push_back({glyph::A, tr(field_ == Enabled ? "hints.toggle" : "hints.change")});
        h.push_back({glyph::X, tr("settings.save")});
    } else if(list_) {
        h.push_back({glyph::A, tr(IsSource(item_) ? "hints.change" : "hints.add")});
        if(IsSource(item_)) {
            h.push_back({glyph::Y, tr("library.options")});
            if(Sources().size() > 1) h.push_back({std::string(glyph::ZL) + " " + glyph::ZR, tr("hints.move")});
        }
    } else if(!inside_) {
        if(HasOptions()) h.push_back({glyph::A, tr("hints.open")});
    } else if(OnUpdateButton()) {
        if(sv_.updater->Get().state != Updater::State::Checking) h.push_back({glyph::A, tr("hints.select_ok")});
    } else {
        // Downloads: where to install (without a choice, a single line that does nothing), two switches, and a link.
        const s32 first = CanChoose() ? 2 : 1;
        const bool toggle = section_ == Update || (section_ == Web && option_ == 0) || (section_ == Downloads && (option_ == first || option_ == first + 1));
        if(section_ != Downloads || option_ > 0 || CanChoose())
            h.push_back({glyph::A, tr(toggle ? "hints.toggle" : section_ == Stores ? "hints.open" : "hints.select_ok")});
    }
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

// ---- Drawing --------------------------------------------------------------------

std::string SettingsTab::Summary(Source s) const {
    const auto &cfg = *sv_.config;
    std::string out;
    const auto add = [&](const std::string &id) { out += (out.empty() ? "" : ", ") + sv_.catalog->CatalogName(s, id); };
    const auto &list = CatalogsOf(cfg, s);
    for(const auto &o : list) if(o.enabled) add(o.url);
    if(!out.empty()) return out;
    return tr(list.empty() ? "settings.not_set" : "settings.none_on");
}

Said SettingsTab::Situation(Source s) const {
    std::size_t parts = 0, items = 0, loading = 0, failed = 0;
    for(const auto &o : CatalogsOf(*sv_.config, s)) {
        const auto *p = sv_.catalog->Root(s, o.url);  // not the folder that may be open in the tab
        if(p == nullptr) continue;
        ++parts;
        items   += p->files.size();
        loading += p->state == CatalogStore::State::Loading;
        failed  += p->state == CatalogStore::State::Error;
    }
    if(parts == 0) return {};
    if(loading > 0) return {Said::Tone::Plain, tr("browse.loading")};
    if(failed > 0) return {Said::Tone::Bad, failed == 1 ? tr("list.failed_one") : trf("list.failed", {std::to_string(failed)})};
    return {Said::Tone::Plain, items == 1 ? tr("list.count_one") : trf("list.count", {std::to_string(items)})};
}

Box SettingsTab::SlideFocus(s32 list, const Box &to) {
    if(focus_of_ != list) for(auto &g : focus_) g = {};
    focus_of_ = list;
    const auto at = [&](s32 i, s32 v) { return static_cast<s32>(focus_[i].To(static_cast<float>(v), 16)); };
    return {at(0, to.x), at(1, to.y), at(2, to.w), at(3, to.h)};
}

static constexpr std::uint64_t kSectionId = 0x5F07, kOutlineId = 0x5F08, kNameId = 0x5F00;

void SettingsTab::Draw(Canvas &c) {
    if(draft_) { DrawForm(c); return; }
    if(list_) { DrawList(c); return; }
    static constexpr struct { const char *name; Icon icon; } kSections[SectionCount] = {
        {"settings.sec_stores", Icon::Stores}, {"settings.sec_downloads", Icon::Downloads}, {"settings.sec_language", Icon::Language},
        {"settings.sec_themes", Icon::Themes}, {"settings.sec_update", Icon::Update}, {"settings.sec_web", Icon::Web}, {"settings.sec_about", Icon::Logo}};
    c.Text(48, 116, tr("nav.settings"), kTitle, kText);
    const auto u = sv_.updater->Get();
    const bool waits = u.state == Updater::State::Available || u.state == Updater::State::Ready || (u.state == Updater::State::Failed && !u.version.empty());
    {   // One mark, that slides to the current section.
        const Canvas::Layer rise = Rise(c, shown_at_, section_);
        Box b = SectionBox(section_);
        b.y = static_cast<s32>(section_y_.To(static_cast<float>(b.y), 16));
        const bool focused = !inside_ && !ask_.Open();
        c.Glass(b.x, b.y, b.w, b.h, 18, c.Hot(kSectionId, focused));
        if(focused) {
            c.Glare(b.x, b.y, b.w, b.h, 18, c.HotAge(kSectionId));
            c.Focus(b.x, b.y, b.w, b.h, 18, kOutlineId);
        }
    }
    for(s32 i = 0; i < SectionCount; ++i) {
        const Box b = SectionBox(i);
        const Canvas::Layer rise = Rise(c, shown_at_, i);
        const float hot = c.Hot(kNameId + static_cast<std::uint64_t>(i), i == section_);
        const Color color{static_cast<u8>(motion::Lerp(kText2.r, kText.r, hot)), static_cast<u8>(motion::Lerp(kText2.g, kText.g, hot)), static_cast<u8>(motion::Lerp(kText2.b, kText.b, hot)), 255};
        c.DrawIcon(kSections[i].icon, b.x + 24, b.y + 24, 40, i == About ? Color{255, 255, 255, 255} : color);
        c.TextFit(b.x + 84, b.y + 23, b.w - 108, tr(kSections[i].name), kBody, color);
        if(i == Update && waits)
            c.RoundRect(b.x + b.w - 42, b.y + 37, 14, 14, 7, kText);
    }
    DrawPanel(c);
}

// The screen in few strokes, with the tabs where they would be.
static void DrawMenuPreview(Canvas &c, const Box &b, bool side) {
    const float k = static_cast<float>(b.w) / kScreenW;
    const auto at = [k](s32 v) { return static_cast<s32>(static_cast<float>(v) * k + 0.5f); };
    const auto block = [&](s32 x, s32 y, s32 w, s32 h, s32 radius, u8 light) { c.RoundRect(b.x + at(x), b.y + at(y), at(w), at(h), at(radius), {255, 255, 255, light}); };
    constexpr u8 kStrong = 220, kSoft = 90, kFaint = 38;
    const s32 dx = side ? 88 : 0, dy = side ? -72 : 0, right = 1864;
    if(side) {
        block(32, 32, 88, 1016, 28, kFaint);
        for(s32 i = 0; i < 8; ++i) block(56, (i < 5 ? 128 : 356) + 88 * i, 40, 40, 14, i == 0 ? kStrong : kSoft);
    } else {
        for(s32 i = 0; i < 5; ++i) block(56 + 236 * i, 52, 196, 36, 18, i == 0 ? kStrong : kSoft);
        for(s32 i = 0; i < 3; ++i) block(right - 40 - 80 * i, 50, 40, 40, 14, kSoft);
    }
    const s32 x = 56 + dx, y = 140 + dy, list = 380, big = right - x - list - 32, h = 500 - dy;
    block(x, y, big, h, 28, kFaint);
    block(x + 56, y + h - 116, 260, 60, 20, kStrong);
    block(x + 56, y + 80, 520, 44, 16, kSoft);
    block(x + 56, y + 152, 380, 26, 12, kSoft);
    for(s32 i = 0; i < 4; ++i) block(right - list, y + (h + 24) / 4 * i, list, (h + 24) / 4 - 24, 20, kFaint);
    const s32 cell = (right - x - 32 * 5) / 6;
    for(s32 i = 0; i < 6; ++i) block(x + (cell + 32) * i, y + h + 44, cell, cell, 20, kSoft);
}

void SettingsTab::DrawTheme(Canvas &c, s32 i, const Option &o) {
    const Box b = ThemeBox(i);
    DrawTile(c, b, 18, inside_ && i == option_ && !ask_.Open(), false);
    DrawMenuPreview(c, b, i == 1);
    const s32 y = b.y + b.h + 20;
    DrawRing(c, b.x, y + 1, o.on);
    c.TextFit(b.x + 56, y, b.w - 56, o.name, kBody, o.on ? kText : kText2);
    c.TextWrap(b.x + 56, y + 44, b.w - 56, 2, o.help, kSmall, kText2);
}

void SettingsTab::DrawPanel(Canvas &c) {
    static constexpr const char *kTitles[SectionCount][2] = {
        {"settings.sec_stores", "settings.stores_text"}, {"settings.dest_title", "settings.dest_text"}, {"settings.sec_language", "settings.language_help"},
        {"settings.sec_themes", "settings.themes_text"}, {"settings.sec_update", "update.text"}, {"settings.sec_web", "webset.text"}, {"settings.sec_about", "settings.about_text"}};
    const float t = motion::EaseOut(motion::Progress(panel_at_, 0.32));
    const Canvas::Layer slide(c, t, (1 - t) * 40, 0);
    c.TextFit(kPanelX, 196, PanelW(), tr(kTitles[section_][0]), kHead, kText);
    c.TextFit(kPanelX, 250, PanelW(), tr(kTitles[section_][1]), kSmall, kText2);
    if(section_ == Update) DrawUpdate(c, kUpdateY);
    if(section_ == About) { DrawAbout(c, 312); return; }
    if(section_ == Web) DrawWeb(c, sv_.config->web ? kWebY : 460);
    if(section_ == Stores) c.TextWrap(kPanelX, 832, PanelW(), 4, tr("notice.short"), kSmall, kText2);

    const auto all = Options();
    // Some come and go by themselves: the network, what the page changes.
    option_ = std::clamp(option_, 0, std::max(0, static_cast<s32>(all.size()) - (section_ == Update ? 0 : 1)));
    for(s32 i = 0; i < static_cast<s32>(all.size()); ++i) {
        const Option &o = all[i];
        const Box b = OptionBox(i);
        if(section_ == Themes) { DrawTheme(c, i, o); continue; }
        if(o.kind == Option::Kind::Button) { DrawButton(c, b, o.name, ButtonStyle::Secondary, inside_ && i == option_ && !ask_.Open()); continue; }
        DrawTile(c, b, 18, inside_ && i == option_ && !ask_.Open(), false);
        s32 x = b.x + 32, right = b.x + b.w - 32;
        if(o.kind == Option::Kind::Choice) {
            DrawRing(c, x, b.y + 36, o.on);
            x += 68;
        } else if(o.kind == Option::Kind::Switch) {
            right -= 88;
            const float on = c.Hot(0x5E77 + static_cast<std::uint64_t>(section_ * 16 + i), o.on);
            c.RoundRect(right, b.y + 32, 88, 48, 24, o.on ? kText : kText3);
            c.RoundRect(right + 5 + static_cast<s32>(40 * on), b.y + 37, 38, 38, 19, o.on ? kOnLight : kRaised);
            right -= 24;
            right -= c.TextRight(right, b.y + 35, tr(o.on ? "settings.on" : "settings.off"), kBody, kText) + 32;
        } else {
            c.TextRight(right, b.y + 32, "\xE2\x80\xBA", kHead, kText2);
            right -= 40;
        }
        if(!o.value.empty()) right -= c.TextRight(right, b.y + 35, c.Fit(o.value, kBody, 420), kBody, ToneColor(o.tone)) + 32;
        c.TextFit(x, b.y + 14, right - x, o.name, kBody, kText);
        c.TextFit(x, b.y + 59, right - x, o.help, kSmall, kText2);
    }
    if(!inside_ || ask_.Open()) return;
    // The buttons draw their own outline, but the way back starts at them.
    const bool button = option_ >= static_cast<s32>(all.size()) || all[option_].kind == Option::Kind::Button;
    const Box f = SlideFocus(section_, option_ >= static_cast<s32>(all.size()) ? kUpdateButton : section_ == Themes ? ThemeBox(option_) : OptionBox(option_));
    if(!button) c.Focus(f.x, f.y, f.w, f.h, 18, kOutlineId);
}

void SettingsTab::DrawUpdate(Canvas &c, s32 y) {
    using State = Updater::State;
    const auto u = sv_.updater->Get();
    const Said now = UpdateStatus(u);
    c.TextFit(kPanelX, y, PanelW(), now.text, kBody, now.tone == Said::Tone::Bad ? kErr : kText);
    const Box &b = kUpdateButton;
    DrawButton(c, b, UpdateLabel(u), u.state == State::Checking ? ButtonStyle::Disabled : u.state == State::Downloading ? ButtonStyle::Secondary : ButtonStyle::Primary, inside_ && OnUpdateButton() && u.state != State::Checking);
    std::string side;
    if(u.state == State::Available) side = pinx::app::HumanSize(u.size);
    else if(u.state == State::Downloading) side = pinx::app::HumanSize(u.done) + " / " + pinx::app::HumanSize(u.size);
    else if(u.state == State::Failed) side = u.detail;
    c.TextFit(b.x + b.w + 32, b.y + 17, PanelW() - b.w - 32, side, kSmall, kText2);
    if(u.state == State::Downloading) c.Bar(kPanelX, y + 58, PanelW(), 12, u.size ? static_cast<double>(u.done) / static_cast<double>(u.size) : 0, true);

    if(u.version.empty()) {
        c.TextWrap(kPanelX, y + 216, PanelW(), 3, tr("update.help"), kSmall, kText2);
        return;
    }
    y += 200;
    if(!Updater::KnowsSelf()) {
        c.TextFit(kPanelX, y, PanelW(), trf("update.where", {Updater::Target()}), kSmall, kWarn);
        y += 50;
    }
    c.TextFit(kPanelX, y, PanelW(), tr("update.news"), kSmall, kText3);
    y += 42;
    c.TextWrap(kPanelX, y, PanelW(), static_cast<std::size_t>((Bottom() - y) / 37), Notes(u), kSmall, kText2);
}

// Where to go, and the code that takes a phone there already inside.
void SettingsTab::DrawWeb(Canvas &c, s32 y) {
    using State = WebPanel::View::State;
    const auto &v = sv_.web->Get();
    if(v.state == State::Off) { c.TextWrap(kPanelX, y, PanelW(), 4, tr("webset.off_text"), kSmall, kText2); return; }
    if(v.state != State::On || !v.code) {
        c.TextWrap(kPanelX, y, PanelW(), 3, tr(v.state == State::NoNetwork ? "webset.no_network" : "webset.starting"), kBody, v.state == State::NoNetwork ? kWarn : kText2);
        return;
    }
    const Box b{kPanelX, y, PanelW(), 400};
    DrawTile(c, b, 18, false);
    // White all around: a camera needs it to find the corners.
    constexpr s32 kDot = 10, kPaper = 376, kEdge = (kPaper - kDot * pinx::app::QrCode::kSide) / 2;
    c.RoundRect(b.x + 12, b.y + 12, kPaper, kPaper, 12, {255, 255, 255, 255});
    for(s32 row = 0; row < pinx::app::QrCode::kSide; ++row) for(s32 at = 0, end; at < pinx::app::QrCode::kSide; at = end + 1) {
        for(end = at; end < pinx::app::QrCode::kSide && v.code->dark[row][end];) ++end;
        if(end > at) c.Rect(b.x + 12 + kEdge + at * kDot, b.y + 12 + kEdge + row * kDot, (end - at) * kDot, kDot, {0, 0, 0, 255});
    }
    const s32 x = b.x + kPaper + 56, w = b.w - kPaper - 88;
    c.TextFit(x, b.y + 24, w, tr("webset.address"), kSmall, kText2);
    c.TextFit(x, b.y + 58, w, v.address, kTitle, kText);
    c.TextFit(x, b.y + 136, w, tr("webset.pin"), kSmall, kText2);
    c.TextFit(x, b.y + 168, DarkButton().x - x - 24, v.pin.substr(0, 3) + " " + v.pin.substr(3), kHuge, kText);
    c.TextWrap(x, b.y + 262, w, 3, tr("webset.how"), kSmall, kText2);
}

void SettingsTab::DrawAbout(Canvas &c, s32 y) {
    const Box b{kPanelX, y, PanelW(), 400};
    DrawTile(c, b, 18, false);
    c.DrawIcon(Icon::Logo, b.x + 40, b.y + 40, 128, {255, 255, 255, 255});
    c.Text(b.x + 208, b.y + 42, "NewBrew", kTitle, kText);
    c.TextFit(b.x + 208, b.y + 108, b.w - 256, trf("settings.version", {APP_VERSION}), kBody, kText2);
    c.TextFit(b.x + 40, b.y + 212, b.w - 80, tr("settings.about_help"), kBody, kText);
    c.TextFit(b.x + 40, b.y + 264, b.w - 80, tr("settings.about_license"), kSmall, kText2);
    c.TextFit(b.x + 40, b.y + 312, b.w - 80, "github.com/grouland/NewBrew", kSmall, kText2);
    c.TextWrap(kPanelX, b.y + b.h + 32, PanelW(), 4, tr("notice.text"), kSmall, kText2);
}

std::string SettingsTab::StoreHas(std::size_t files, std::size_t folders, const std::string &message) {
    const auto count = [](std::size_t n, const char *one, const char *many) { return n == 1 ? tr(one) : trf(many, {std::to_string(n)}); };
    return JoinDot({count(files, "list.count_one", "list.count"), folders == 0 ? "" : count(folders, "list.folder_one", "list.folders"), OneLine(message)});
}

Said SettingsTab::StoreStatus(const Services &sv, Source s, const std::string &catalog) {
    const auto *part = sv.catalog->Root(s, catalog);
    if(!part) return {Said::Tone::Plain, tr("settings.disabled")};
    if(part->state == CatalogStore::State::Loading) return {Said::Tone::Plain, tr("browse.loading")};
    if(part->state == CatalogStore::State::Error) return {Said::Tone::Bad, ErrorText(part->error, part->error_text)};
    return {Said::Tone::Plain, StoreHas(part->files.size(), part->folders.size(), part->message)};
}

void SettingsTab::DrawList(Canvas &c) {
    const Source s = *list_;
    c.Text(48, 116, ListTitle(s), kTitle, kText);
    for(s32 r = 0; r < kListRows && top_ + r < Items(); ++r) {
        const s32 i = top_ + r;
        const Box b = RowBox(r);
        const Canvas::Layer rise = Rise(c, shown_at_, r);
        DrawTile(c, b, 18, i == item_ && !HasOverlay(), false);
        if(i == Items() - 1) {
            c.TextFit(b.x + 32, b.y + 35, b.w - 64, "+  " + tr("settings.add_catalog"), kBody, kText);
            continue;
        }
        const std::string id = Sources()[i].url;
        c.TextFit(b.x + 32, b.y + 14, 440, sv_.catalog->CatalogName(s, id), kBody, kText);
        c.TextFit(b.x + 504, b.y + 16, b.w - 784, id, kSmall, kText2);
        DrawPill(c, OptionsBox(r), std::string(glyph::Y) + "  " + tr("library.options"));

        const Said said = StoreStatus(sv_, s, id);
        c.TextFit(b.x + 32, b.y + 59, b.w - 312, said.text, kSmall, ToneColor(said.tone));
    }
    if(HasOverlay()) return;
    const Canvas::Layer rise = Rise(c, shown_at_, item_ - top_);
    const Box f = SlideFocus(SectionCount, RowBox(item_ - top_));
    c.Focus(f.x, f.y, f.w, f.h, 18, kOutlineId);
}

void SettingsTab::DrawForm(Canvas &c) {
    const auto &d = *draft_;
    c.Text(48, 116, tr(editing_ < 0 ? "settings.add_catalog" : "settings.edit_catalog"), kTitle, kText);
    std::string mask;
    if(!d.password.empty()) for(int i = 0; i < 8; ++i) mask += "\xE2\x80\xA2";  // says nothing about its length
    DrawPill(c, SaveBox(), std::string(glyph::X) + "  " + tr("settings.save"));
    const std::string none = tr("settings.optional");
    const struct { const char *name, *help; std::string value, empty; } rows[FieldCount] = {
        {"settings.protocol", "settings.protocol_help", address_.protocol, ""},
        {"settings.host", "settings.host_help", address_.host, tr("settings.required")},
        {"settings.port", "settings.port_help", address_.port, none},
        {"settings.path", "settings.path_help", address_.path, ""},
        {"settings.user", "settings.user_help", d.username, none},
        {"settings.password", "settings.password_help", mask, none},
        {"settings.catalog_name", "settings.name_help", d.name, none},
        {"settings.enabled", "settings.enabled_help", tr(d.enabled ? "settings.yes" : "settings.no"), ""},
    };
    for(s32 i = 0; i < FieldCount; ++i) {
        const Box b = FieldBox(i);
        const Canvas::Layer rise = Rise(c, shown_at_, i);
        DrawTile(c, b, 18, i == field_ && !ask_.Open(), false);
        c.TextFit(b.x + 32, b.y + 21, 250, tr(rows[i].name), kBody, kText);
        const bool empty = rows[i].value.empty();
        const s32 value = c.TextRight(b.x + b.w - 32, b.y + 21, c.Fit(empty ? rows[i].empty : rows[i].value, kBody, 700), kBody, empty ? kText3 : kText);
        c.TextFit(b.x + 300, b.y + 24, std::min(760, b.w - 300 - value - 56), tr(rows[i].help), kSmall, kText2);
    }
    if(ask_.Open()) return;
    const Canvas::Layer rise = Rise(c, shown_at_, field_);
    const Box f = SlideFocus(SectionCount + 1, FieldBox(field_));
    c.Focus(f.x, f.y, f.w, f.h, 18, kOutlineId);
}

void SettingsTab::DrawOverlay(Canvas &c) {
    if(ask_.Open()) { ask_.Draw(c); return; }
    const float t = c.Enter();
    const Canvas::Layer pop(c, t, 0, 0, 0.94f + 0.06f * t, 960, 540);
    c.Shadow(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 22, 48, 0.6f);
    c.Glass(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 22, 0.25f);
    c.TextFit(608, 412, 704, tr("settings.remove_title"), kTitle, kText);
    c.TextWrap(608, 484, 704, 2, trf("settings.remove_text", {sv_.catalog->CatalogName(*list_, Sources()[item_].url)}), kBody, kText);
    DrawButton(c, kYes, tr("hints.remove"), ButtonStyle::Secondary, remove_yes_);
    DrawButton(c, kNo, tr("hints.cancel"), ButtonStyle::Primary, !remove_yes_);
}

}
