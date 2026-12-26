#pragma once

#include <array>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// Opening screen: a highlight, its short list, and rows built from what the
// catalogs really contain.
class DiscoverTab : public Screen {
    public:
        explicit DiscoverTab(const Services &sv) : Screen(sv) {}

        void Tick() override;
        void Draw(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        bool HasOverlay() const override { return panel_.Open(); }
        void DrawOverlay(Canvas &c) override { panel_.Draw(c); }
        void OnEnter() override { slide_ = 0; last_tick_ = -1; }
        EntryRef Ambient() const override;
        float AmbientLevel() const override { return stay_top_ ? 0.65f : 0.5f; }

    private:
        static constexpr std::size_t kHighlights = 5, kMaxRails = 6, kMinItems = 4, kRailItems = 24;
        // The highlight takes the height that the page has to spare.
        static s32 PanelH()    { return theme::Bottom() - 496; }
        static Box PanelBox()  { return {48, 120, theme::Right() - 488, PanelH()}; }
        static Box ButtonBox() { return {96, PanelH() + 16, 300, 72}; }
        static s32 TopRailY()  { return PanelH() + 152; }
        static Box ListBox(s32 i) { const s32 h = (PanelH() - 40) / 5; return {theme::Right() - 416, 120 + (h + 10) * i, 416, h}; }
        static constexpr s32 RailY(s32 i) { return 120 + 372 * i; }

        static constexpr double kSlideTime = 7;  // seconds of each highlight

        enum class Area { Button, List, Rails };

        std::array<std::uint32_t, kSourceCount> revisions_{};
        std::vector<EntryRef> highlights_;
        std::vector<Rail>     rails_;
        s32  shown_ = 0;              // highlight on display
        Area area_  = Area::Button;
        s32  rail_  = 0;              // focused row
        bool stay_top_ = true;        // highlight visible; false: rows only

        // The highlight changes by itself while the button has the focus.
        double   slide_ = 0, last_tick_ = -1;
        EntryRef art_, old_art_;
        double   art_start_ = -100;
        motion::Glide scroll_;        // y of the first row

        FilterPanel   panel_;

        s32  Showing() const;  // 0 everything, else 1 + the tab
        bool Shows(Source s) const { const s32 i = Showing(); return i == 0 || i == 1 + static_cast<s32>(s); }
        // Shown and with a store: one that is not shown counts as not there.
        bool InUse(Source s) const { return Shows(s) && sv_.catalog->Current(s).state != CatalogStore::State::NoSource; }
        void Show(s32 i);
        void OpenPanel();
        void Rebuild();
        void DrawArt(Canvas &c, const Entry &e, float alpha);
        void DrawTop(Canvas &c);
        bool Loading() const;
        void ToTop() { stay_top_ = true; area_ = Area::Button; rail_ = 0; }
        s32  FirstRail() const { return std::max(0, rail_ - 1); }
        void MessageAction();
};

}
