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

    private:
        static constexpr std::size_t kHighlights = 5, kMaxRails = 6, kMinItems = 4, kRailItems = 24;
        static constexpr Box kPanel{48, 120, 1384, 520};
        static constexpr Box kButton{96, 536, 300, 72};
        static constexpr s32 kTopRailY = 672;
        static constexpr Box ListBox(s32 i) { return {1456, 120 + 106 * i, 416, 96}; }
        static constexpr s32 RailY(s32 i) { return 120 + 372 * i; }

        enum class Area { Button, List, Rails };

        std::uint32_t revisions_[2] = {};
        std::vector<EntryRef> highlights_;
        std::vector<Rail>     rails_;
        s32  shown_ = 0;              // highlight on display
        Area area_  = Area::Button;
        s32  rail_  = 0;              // focused row
        bool stay_top_ = true;        // highlight visible; false: rows only

        void Rebuild();
        void DrawTop(Canvas &c);
        bool Loading() const;
        void ToTop() { stay_top_ = true; area_ = Area::Button; rail_ = 0; }
        s32  FirstRail() const { return std::max(0, rail_ - 1); }
        void MessageAction();
};

}
