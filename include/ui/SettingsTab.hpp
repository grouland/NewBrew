#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// Sections on the left, what each one has on the right. From Stores, one step in is
// the list of catalogs of each tab and, from there, the form of a store or catalog.
class SettingsTab : public Screen {
    public:
        explicit SettingsTab(const Services &sv) : Screen(sv) {}

        void OnEnter() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return removing_ || ask_.Open(); }
        void DrawOverlay(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        static Said StoreStatus(const Services &sv, Source s, const std::string &catalog);  // what came of it
        static std::string StoreHas(std::size_t files, std::size_t folders, const std::string &message);
        // The version of the app: where it is, its button and what the release says. The page has the same.
        static Said UpdateStatus(const pinx::app::Updater::Snapshot &u);
        static std::string UpdateLabel(const pinx::app::Updater::Snapshot &u);
        static std::string NotesText(const std::string &notes);  // without the marks of Markdown
        void StoresChanged();  // by a browser, maybe with this list or its form open
        // The shortcut of the frame: its section, with the download already going. A version that
        // is ready only gets the focus; asking again, from there, puts it in place.
        void OpenUpdate();
        void ShowStores(Source s);  // the list of that tab, asked by another screen
        EntryRef Ambient() const override { return BestRated(*sv_.catalog); }
        float AmbientLevel() const override { return kCalmLight; }

    private:
        using Updater = pinx::app::Updater;
        enum Section : s32 { Stores, Downloads, Language, Themes, Update, Web, About, SectionCount };
        static constexpr Box SectionBox(s32 i) { return {48, 200 + 100 * i, 420, 88}; }
        static constexpr s32 kPanelX = 516;
        static s32 PanelW() { return theme::Right() - kPanelX; }
        static constexpr s32 kWebY = 560;
        // Beside the PIN. It comes after the two lines of the section.
        static Box DarkButton() { return {theme::Right() - 392, kWebY + 152, 360, 72}; }
        // Side by side: the screen as it would be and, under it, the name.
        static Box ThemeBox(s32 i) { const s32 w = (PanelW() - 24) / 2; return {kPanelX + (w + 24) * i, 312, w, w * 9 / 16}; }
        Box OptionBox(s32 i) const {
            if(section_ == Themes) { Box b = ThemeBox(i); b.h += 136; return b; }
            return section_ == Web && i == 2 ? DarkButton() : Box{kPanelX, 312 + 124 * i, PanelW(), 112};
        }
        static constexpr s32 kUpdateOption = 2;  // its button, after the switches
        static constexpr s32 kUpdateY = 324 + 124 * kUpdateOption;
        static constexpr Box kUpdateButton{kPanelX, kUpdateY + 104, 560, 72};

        // A line of the panel: something to choose, to turn on or to open.
        struct Option {
            enum class Kind { Choice, Switch, Link, Button } kind = Kind::Link;  // Button: at DarkButton()
            std::string name, help, value;
            bool on = false;
            std::function<void()> act;  // empty: nothing to do here
            Said::Tone tone = Said::Tone::Plain;  // of the value
        };

        // List of catalogs
        static Box RowBox(s32 i) { return {48, 200 + 124 * i, theme::Right() - 48, 112}; }
        static constexpr s32 kListRows = 6;
        static Box OptionsBox(s32 i) { return {theme::Right() - 248, 224 + 124 * i, 224, 64}; }
        static Box FieldBox(s32 i) { return {48, 192 + 92 * i, theme::Right() - 48, 84}; }
        static Box SaveBox() { return {theme::Right() - 232, 108, 232, 64}; }
        static constexpr Box kDialog{560, 380, 800, 320};
        static constexpr Box kYes{608, 596, 336, 72}, kNo{976, 596, 336, 72};

        s32    section_ = Stores, option_ = 0;
        bool   inside_ = false;  // the focus is on the panel
        double panel_at_ = 0;    // when the section appeared
        SpaceInfo space_[2];     // SD card and console, read on the way in
        // Text of the release, made once per version.
        std::string notes_, notes_of_;
        double shown_at_ = 0;  // when this list appeared
        // The mark of the section, and the outline of the row in focus: they slide as the pill of the header does.
        motion::Glide section_y_, focus_[4];
        s32 focus_of_ = -1;  // the list it is on: from one to another it does not travel
        Box SlideFocus(s32 list, const Box &to);

        // List of catalogs, and the row that adds another.
        std::optional<Source> list_;
        s32  item_ = 0, top_ = 0;
        bool removing_ = false, remove_yes_ = false;

        // Form. The draft only reaches the settings when saved.
        // The fields and their order are those of Tinfoil.
        enum Field : s32 { Protocol, Host, Port, Path, User, Password, Title, Enabled, FieldCount };
        std::optional<pinx::app::CatalogSource> draft_;
        pinx::app::StoreAddress address_;  // of the draft, in parts
        s32    editing_ = -1;  // index in Sources(), -1 for a new one
        pinx::app::CatalogSource original_;  // that one, as it was when the form opened
        s32    field_ = 0;
        Dialog ask_;

        std::vector<pinx::app::CatalogSource> &Sources() const {
            return CatalogsOf(*sv_.config, *list_);
        }
        s32  Items() const { return static_cast<s32>(Sources().size()) + 1; }
        bool IsSource(s32 i) const { return i >= 0 && i < Items() - 1; }

        std::vector<Option> Options();
        // The button of Update comes after its options.
        s32  Focusable() { return static_cast<s32>(Options().size()) + (section_ == Update ? 1 : 0); }
        bool OnUpdateButton() const { return section_ == Update && option_ == kUpdateOption; }
        bool HasOptions() const { return section_ != About; }
        void SelectSection(s32 i);
        void Act();
        void SetLanguage(const std::string &lang);
        void AskWhichTab();
        void ActUpdate();
        const std::string &Notes(const Updater::Snapshot &u);
        void DrawPanel(Canvas &c);
        void DrawTheme(Canvas &c, s32 i, const Option &o);
        void DrawUpdate(Canvas &c, s32 y);
        void DrawAbout(Canvas &c, s32 y);
        void DrawWeb(Canvas &c, s32 y);
        void Save();
        void OpenList(Source s);
        void SelectItem(s32 i);
        void ActivateItem();
        void OpenForm(s32 i);  // the row of an existing catalog, or the last one to add
        void EditField(s32 f);
        void TypeAddress(const std::string &text);  // a host, or a whole address
        void SaveForm();
        void LeaveForm();      // asks first when something changed
        void CloseForm() { draft_.reset(); shown_at_ = motion::Now(); }
        bool Changed() const { return *draft_ != original_; }
        void AskOptions();     // what can be done with the catalog in focus
        void Rename();
        void Move(s32 d);  // the catalog in focus, up or down
        void AskRemove() { removing_ = true; remove_yes_ = false; }
        void Remove();
        void DrawList(Canvas &c);
        void DrawForm(Canvas &c);
        std::string Summary(Source s) const;    // names of the stores in use
        Said Situation(Source s) const;         // "519 itens"
};

}
