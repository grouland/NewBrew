#include <ui/SettingsTab.hpp>

#include <app/I18n.hpp>
#include <install/NcmWrapper.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

void SettingsTab::Save() {
    if(!sv_.config->Save()) sv_.shell->Toast(tr("settings.save_failed"));
}

void SettingsTab::Change(s32 row) {
    switch(row) {
        case Language:
            sv_.config->language = sv_.config->language == "pt-BR" ? "en-US" : "pt-BR";
            sv_.shell->LanguageChanged();
            break;
        case Destination:
            if(!pinx::install::CanInstall()) return;
            sv_.config->install_to_nand = !sv_.config->install_to_nand;
            break;
        case DeleteAfter: sv_.config->delete_after_install = !sv_.config->delete_after_install; break;
        case GamesUrl:    OpenList(Source::Games); return;
        case PortsUrl:    OpenList(Source::Ports); return;
        default: return;
    }
    Save();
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
    if(item_ < Fixed()) {
        sv_.config->default_ports = !sv_.config->default_ports;
        Save();
        sv_.catalog->Reload(*list_);
    } else {
        OpenForm(item_);
    }
}

void SettingsTab::Rename() {
    auto &s = Sources()[item_ - Fixed()];
    const auto text = AskText(tr("settings.catalog_name"), sv_.catalog->CatalogName(*list_, s.url), 40);
    if(!text || *text == sv_.catalog->CatalogName(*list_, s.url)) return;
    s.name = *text;  // empty goes back to the host
    Save();
}

void SettingsTab::Remove() {
    removing_ = false;
    Sources().erase(Sources().begin() + (item_ - Fixed()));
    Save();
    sv_.catalog->Reload(*list_);
    SelectItem(item_);
}

// ---- Form of a store ------------------------------------------------------------

void SettingsTab::OpenForm(s32 i) {
    const bool add = !IsSource(i);
    editing_ = add ? -1 : i - Fixed();
    draft_   = add ? pinx::app::CatalogSource{} : Sources()[editing_];
    field_   = Address;
    shown_at_ = motion::Now();
    if(!add) return;
    // Straight to the keyboard: most catalogs only need the address.
    EditField(Address);
    if(draft_->url.empty()) CloseForm();
    else field_ = Store;
}

bool SettingsTab::Changed() const {
    const auto old = editing_ < 0 ? pinx::app::CatalogSource{} : Sources()[editing_];
    return draft_->url != old.url || draft_->name != old.name || draft_->username != old.username || draft_->password != old.password;
}

void SettingsTab::EditField(s32 f) {
    auto &d = *draft_;
    if(f == Store) { SaveForm(); return; }
    if(f == Name) {
        if(const auto text = AskText(tr("settings.catalog_name"), d.name, 40)) d.name = *text;
    } else if(f == User) {
        if(const auto text = AskText(tr("settings.user"), d.username, 100)) d.username = *text;
    } else if(f == Password) {
        if(const auto text = AskText(tr("settings.password"), d.password, 100, true)) d.password = *text;
    } else {
        const auto text = AskText(tr("settings.address"), d.url.empty() ? "https://" : d.url, 500);
        if(!text || text->empty() || *text == "https://" || *text == "http://") return;
        d.url = text->find("://") == std::string::npos ? "https://" + *text : *text;
        pinx::app::TakeLogin(d);  // "https://user:password@host" fills the other fields
    }
}

void SettingsTab::SaveForm() {
    auto &sources = Sources();
    for(s32 i = 0; i < static_cast<s32>(sources.size()); ++i) {
        if(i == editing_ || sources[i].url != draft_->url) continue;
        sv_.shell->Toast(tr("settings.repeated"));
        return;
    }
    const auto old = editing_ < 0 ? pinx::app::CatalogSource{} : sources[editing_];
    const bool reload = draft_->url != old.url || draft_->username != old.username || draft_->password != old.password;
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
        else if(k & key::A) EditField(field_);
        else if((k & key::Up) && field_ > 0) --field_;
        else if((k & key::Down) && field_ < FieldCount - 1) ++field_;
        return;
    }
    if(list_) {
        if(k & key::B) { list_.reset(); shown_at_ = motion::Now(); }
        else if(k & key::A) ActivateItem();
        else if((k & key::Y) && IsSource(item_)) Rename();
        else if((k & key::X) && IsSource(item_)) AskRemove();
        else if(k & key::Up) SelectItem(item_ - 1);
        else if(k & key::Down) SelectItem(item_ + 1);
        return;
    }
    if(k & key::B) sv_.shell->GoTo(Tab::Discover);
    else if(k & key::A) Change(sel_);
    else if((k & key::Up) && sel_ > 0) --sel_;
    else if((k & key::Down) && sel_ < Count - 1) ++sel_;
}

void SettingsTab::OnTap(s32 x, s32 y) {
    if(ask_.Open()) { ask_.OnTap(x, y); return; }
    if(removing_) {
        if(kYes.Has(x, y)) Remove();
        else if(kNo.Has(x, y) || !kDialog.Has(x, y)) removing_ = false;
        return;
    }
    if(draft_) {
        for(s32 i = 0; i < FieldCount; ++i) {
            if(!RowBox(i).Has(x, y)) continue;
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
            if(IsSource(item_) && RenameBox(r).Has(x, y)) Rename();
            else if(IsSource(item_) && RemoveBox(r).Has(x, y)) AskRemove();
            else ActivateItem();
            return;
        }
        return;
    }
    for(s32 i = 0; i < Count; ++i) {
        if(!RowBox(i).Has(x, y)) continue;
        sel_ = i;
        Change(i);
        return;
    }
}

void SettingsTab::OnDrag(s32, s32 dy) {
    if(list_ && !draft_ && !removing_ && dy != 0) SelectItem(item_ + dy);
}

Hints SettingsTab::GetHints() const {
    Hints h;
    if(draft_) {
        h.push_back({glyph::A, tr(field_ == Store ? "settings.save" : "hints.change")});
    } else if(list_) {
        h.push_back({glyph::A, tr(IsSource(item_) ? "hints.change" : item_ < Fixed() ? "hints.toggle" : "hints.add")});
        if(IsSource(item_)) {
            h.push_back({glyph::Y, tr("hints.rename")});
            h.push_back({glyph::X, tr("hints.remove")});
        }
    } else if(sel_ != About) {
        h.push_back({glyph::A, tr(sel_ == GamesUrl || sel_ == PortsUrl ? "hints.open" : sel_ == DeleteAfter ? "hints.toggle" : "hints.change")});
    }
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

// ---- Drawing --------------------------------------------------------------------

std::string SettingsTab::Summary(Source s) const {
    const auto &cfg = *sv_.config;
    const auto &own = s == Source::Ports ? cfg.ports : cfg.games;
    const bool standard = s == Source::Ports && cfg.default_ports;
    const std::size_t n = own.size() + (standard ? 1 : 0);
    if(n == 0) return tr("settings.not_set");
    if(n == 1) return sv_.catalog->CatalogName(s, standard ? "" : own.front().url);
    return trf("settings.catalogs_n", {std::to_string(n)});
}

void SettingsTab::Draw(Canvas &c) {
    if(draft_) { DrawForm(c); return; }
    if(list_) { DrawList(c); return; }
    const auto &cfg = *sv_.config;
    c.Text(48, 116, tr("nav.settings"), kTitle, kText);
    const struct { const char *name, *help; std::string value; } rows[Count] = {
        {"settings.language", "settings.language_help", tr(cfg.language == "pt-BR" ? "settings.lang_ptbr" : "settings.lang_en")},
        {"settings.games_catalog", "settings.catalog_help", Summary(Source::Games)},
        {"settings.ports_catalog", "settings.catalog_help", Summary(Source::Ports)},
        {"settings.destination", pinx::install::CanInstall() ? "settings.dest_help" : "settings.games_folder_help", TargetName(cfg.install_to_nand)},
        {"settings.delete_after", "settings.delete_after_help", tr(cfg.delete_after_install ? "settings.on" : "settings.off")},
        {"settings.about", "settings.about_help", "NewBrew " APP_VERSION " \xC2\xB7 PortNX 2.2.0"},
    };
    for(s32 i = 0; i < Count; ++i) {
        const Box b = RowBox(i);
        const Canvas::Layer rise = Rise(c, shown_at_, i);
        DrawTile(c, b, 18, i == sel_);
        c.TextFit(b.x + 32, b.y + 14, 1000, tr(rows[i].name), kBody, kText);
        c.TextFit(b.x + 32, b.y + 59, 1000, tr(rows[i].help), kSmall, kText2);
        c.TextRight(1840, b.y + 35, c.Fit(rows[i].value, kBody, 700), kBody, kText);
    }
}

void SettingsTab::DrawList(Canvas &c) {
    const Source s = *list_;
    c.Text(48, 116, tr(s == Source::Games ? "settings.games_catalog" : "settings.ports_catalog"), kTitle, kText);
    for(s32 r = 0; r < kListRows && top_ + r < Items(); ++r) {
        const s32 i = top_ + r;
        const Box b = RowBox(r);
        const Canvas::Layer rise = Rise(c, shown_at_, r);
        DrawTile(c, b, 18, i == item_ && !removing_);
        if(i == Items() - 1) {
            c.TextFit(b.x + 32, b.y + 35, 1300, "+  " + tr("settings.add_catalog"), kBody, kText);
            continue;
        }
        const std::string id = IsSource(i) ? Sources()[i - Fixed()].url : "";
        c.TextFit(b.x + 32, b.y + 14, 440, sv_.catalog->CatalogName(s, id), kBody, kText);
        if(IsSource(i)) {
            c.TextFit(b.x + 504, b.y + 16, 792, id, kSmall, kText2);
            DrawPill(c, RenameBox(r), std::string(glyph::Y) + "  " + tr("hints.rename"));
            DrawPill(c, RemoveBox(r), std::string(glyph::X) + "  " + tr("hints.remove"));
        } else {
            c.TextRight(1840, b.y + 35, tr(sv_.config->default_ports ? "settings.on" : "settings.off"), kBody, kText);
        }

        const auto *part = sv_.catalog->Root(s, id);
        std::string status;
        bool failed = false;
        if(!part) status = tr("settings.default_help");
        else if(part->state == CatalogStore::State::Loading) status = tr("browse.loading");
        else if(part->state == CatalogStore::State::Error) {
            status = ErrorText(part->error, part->error_text);
            failed = true;
        } else {
            const auto count = [](std::size_t n, const char *one, const char *many) {
                return n == 1 ? tr(one) : trf(many, {std::to_string(n)});
            };
            status = JoinDot({count(part->files.size(), "list.count_one", "list.count"),
                              part->folders.empty() ? "" : count(part->folders.size(), "list.folder_one", "list.folders")});
        }
        c.TextFit(b.x + 32, b.y + 59, 1264, status, kSmall, failed ? kErr : kText2);
    }
}

void SettingsTab::DrawForm(Canvas &c) {
    const auto &d = *draft_;
    c.Text(48, 116, tr(editing_ < 0 ? "settings.add_catalog" : "settings.edit_catalog"), kTitle, kText);
    std::string mask;
    if(!d.password.empty()) for(int i = 0; i < 8; ++i) mask += "\xE2\x80\xA2";  // says nothing about its length
    const struct { const char *name, *help; std::string value; } rows[FieldCount] = {
        {"settings.address", "settings.address_help", d.url},
        {"settings.catalog_name", "settings.name_help", d.name},
        {"settings.user", "settings.user_help", d.username},
        {"settings.password", "settings.password_help", mask},
        {"settings.save", "settings.save_help", ""},
    };
    for(s32 i = 0; i < FieldCount; ++i) {
        const Box b = RowBox(i);
        const Canvas::Layer rise = Rise(c, shown_at_, i);
        DrawTile(c, b, 18, i == field_ && !ask_.Open());
        c.TextFit(b.x + 32, b.y + 14, 860, tr(rows[i].name), kBody, kText);
        c.TextFit(b.x + 32, b.y + 59, 860, tr(rows[i].help), kSmall, kText2);
        if(i == Store) continue;
        const bool empty = rows[i].value.empty();
        c.TextRight(1840, b.y + 35, c.Fit(empty ? tr("settings.optional") : rows[i].value, kBody, 860), kBody, empty ? kText3 : kText);
    }
}

void SettingsTab::DrawOverlay(Canvas &c) {
    if(ask_.Open()) { ask_.Draw(c); return; }
    const float t = c.Enter();
    const Canvas::Layer pop(c, t, 0, 0, 0.94f + 0.06f * t, 960, 540);
    c.Shadow(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 22, 48, 0.6f);
    c.Glass(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 22, 0.25f);
    c.TextFit(608, 412, 704, tr("settings.remove_title"), kTitle, kText);
    c.TextWrap(608, 484, 704, 2, trf("settings.remove_text", {sv_.catalog->CatalogName(*list_, Sources()[item_ - Fixed()].url)}), kBody, kText);
    DrawButton(c, kYes, tr("hints.remove"), ButtonStyle::Secondary, remove_yes_);
    DrawButton(c, kNo, tr("hints.cancel"), ButtonStyle::Primary, !remove_yes_);
}

}
