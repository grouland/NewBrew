#pragma once

#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// Opening screen: a highlight, its short list, and rows built from what the
// two catalogs really contain.
class DiscoverTab : public Screen {
    public:
        explicit DiscoverTab(const Services &sv) : Screen(sv) {}

        void Tick() override;
        void Draw(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        void OnEnter() override { slide_ = 0; last_tick_ = -1; }
        EntryRef Ambient() const override;
        float AmbientLevel() const override { return stay_top_ ? 0.65f : 0.5f; }

    private:
        static constexpr std::size_t kHighlights = 5, kMaxRails = 6, kMinItems = 4, kRailItems = 24;
        static constexpr Box kPanel{48, 120, 1384, 520};
        // What to show: everything, only games, only ports. Over the art of the panel.
        static constexpr Box kShow[] = {{920, 140, 148, 52}, {1076, 140, 148, 52}, {1232, 140, 180, 52}};
        static constexpr Box kButton{96, 536, 300, 72};
        static constexpr s32 kTopRailY = 672;
        static constexpr Box ListBox(s32 i) { return {1456, 120 + 106 * i, 416, 96}; }
        static constexpr s32 RailY(s32 i) { return 120 + 372 * i; }

        static constexpr double kSlideTime = 7;  // seconds of each highlight

        enum class Area { Button, List, Rails };

        std::uint32_t revisions_[2] = {};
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

        s32  Showing() const;  // index in kShow
        bool Shows(Source s) const { const s32 i = Showing(); return i == 0 || (i == 1) == (s == Source::Games); }
        void Show(s32 i);
        void DrawShow(Canvas &c);
        void Rebuild();
        void DrawArt(Canvas &c, const Entry &e, float alpha);
        void DrawTop(Canvas &c);
        bool Loading() const;
        void ToTop() { stay_top_ = true; area_ = Area::Button; rail_ = 0; }
        s32  FirstRail() const { return std::max(0, rail_ - 1); }
        void MessageAction();
};

}
