#pragma once

#include <algorithm>
#include <optional>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// The settings and, one step in, the list of catalogs of each tab.
class SettingsTab : public Screen {
    public:
        explicit SettingsTab(const Services &sv) : Screen(sv) {}

        void OnEnter() override { list_.reset(); removing_ = false; shown_at_ = motion::Now(); }
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return removing_; }
        void DrawOverlay(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;

    private:
        enum Row : s32 { Language, GamesUrl, PortsUrl, Destination, DeleteAfter, About, Count };
        static constexpr Box RowBox(s32 i) { return {48, 200 + 124 * i, 1824, 112}; }
        static constexpr s32 kListRows = 6;
        static constexpr Box RenameBox(s32 i) { return {1376, 224 + 124 * i, 232, 64}; }
        static constexpr Box RemoveBox(s32 i) { return {1624, 224 + 124 * i, 224, 64}; }
        static constexpr Box kDialog{560, 380, 800, 320};
        static constexpr Box kYes{608, 596, 336, 72}, kNo{976, 596, 336, 72};

        s32    sel_ = 0;
        double shown_at_ = 0;  // when this list appeared

        // List of catalogs: the default server (Ports only), the ones added by
        // the user and the row that adds another.
        std::optional<Source> list_;
        s32  item_ = 0, top_ = 0;
        bool removing_ = false, remove_yes_ = false;

        std::vector<pinx::app::CatalogSource> &Sources() const {
            return *list_ == Source::Ports ? sv_.config->ports : sv_.config->games;
        }
        s32  Fixed() const { return *list_ == Source::Ports ? 1 : 0; }
        s32  Items() const { return Fixed() + static_cast<s32>(Sources().size()) + 1; }
        bool IsSource(s32 i) const { return i >= Fixed() && i < Items() - 1; }

        void Change(s32 row);
        void Save();
        void OpenList(Source s);
        void SelectItem(s32 i);
        void ActivateItem();
        void EditUrl(s32 i);  // the row of an existing catalog, or the last one to add
        void Rename();
        void AskRemove() { removing_ = true; remove_yes_ = false; }
        void Remove();
        void DrawList(Canvas &c);
        std::string Summary(Source s) const;
};

}
