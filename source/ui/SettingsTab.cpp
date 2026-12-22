#include <ui/SettingsTab.hpp>

#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

void SettingsTab::EditUrl(Source s) {
    std::string &url = s == Source::Games ? sv_.config->games_url : sv_.config->server_url;
    const auto text = AskText(tr(s == Source::Games ? "settings.games_catalog" : "settings.ports_catalog"), url, 500);
    if(!text || *text == url) return;
    url = *text;
    if(!sv_.config->Save()) sv_.shell->Toast(tr("settings.save_failed"));
    sv_.catalog->Reload(s);
}

void SettingsTab::Change(s32 row) {
    switch(row) {
        case Language:
            sv_.config->language = sv_.config->language == "pt-BR" ? "en-US" : "pt-BR";
            sv_.shell->LanguageChanged();
            break;
        case Destination: sv_.config->install_to_nand = !sv_.config->install_to_nand; break;
        case GamesUrl:    EditUrl(Source::Games); return;
        case PortsUrl:    EditUrl(Source::Ports); return;
        default: return;
    }
    if(!sv_.config->Save()) sv_.shell->Toast(tr("settings.save_failed"));
}

void SettingsTab::OnButton(u64 k) {
    if(k & key::B) sv_.shell->GoTo(Tab::Discover);
    else if(k & key::A) Change(sel_);
    else if((k & key::Up) && sel_ > 0) --sel_;
    else if((k & key::Down) && sel_ < Count - 1) ++sel_;
}

void SettingsTab::OnTap(s32 x, s32 y) {
    for(s32 i = 0; i < Count; ++i) {
        if(!RowBox(i).Has(x, y)) continue;
        sel_ = i;
        Change(i);
        return;
    }
}

Hints SettingsTab::GetHints() const {
    Hints h;
    if(sel_ != About) h.push_back({glyph::A, tr("hints.change")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

void SettingsTab::Draw(Canvas &c) {
    const auto &cfg = *sv_.config;
    c.Text(48, 116, tr("nav.settings"), kTitle, kText);
    const struct { const char *name, *help; std::string value; } rows[Count] = {
        {"settings.language", "settings.language_help", tr(cfg.language == "pt-BR" ? "settings.lang_ptbr" : "settings.lang_en")},
        {"settings.games_catalog", "settings.catalog_help", cfg.games_url.empty() ? tr("settings.not_set") : cfg.games_url},
        {"settings.ports_catalog", "settings.catalog_help", cfg.server_url.empty() ? tr("settings.default_server") : cfg.server_url},
        {"settings.destination", "settings.dest_help", DestinationName(cfg.install_to_nand)},
        {"settings.about", "settings.about_help", "NewBrew " APP_VERSION " \xC2\xB7 PortNX 2.2.0"},
    };
    for(s32 i = 0; i < Count; ++i) {
        const Box b = RowBox(i);
        if(i == sel_) c.Focus(b.x, b.y, b.w, b.h, 16, kBg);
        c.RoundRect(b.x, b.y, b.w, b.h, 16, kSurface);
        c.TextFit(b.x + 32, b.y + 14, 1000, tr(rows[i].name), kBody, kText);
        c.TextFit(b.x + 32, b.y + 59, 1000, tr(rows[i].help), kSmall, kText2);
        c.TextRight(1840, b.y + 35, c.Fit(rows[i].value, kBody, 700), kBody, kText);
    }
}

}
