#pragma once

#include <set>
#include <string>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// The grid of one catalog, with folders, filters and sorting. The app has two:
// Games and Ports.
class BrowseTab : public Screen {
    public:
        BrowseTab(const Services &sv, Source source) : Screen(sv), source_(source) {}

        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return panel_ != Panel::None; }
        void DrawOverlay(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return sel_ < static_cast<s32>(view_.size()) ? view_[sel_] : nullptr; }

    private:
        static constexpr s32 kCols = 6, kRows = 2, kCell = 274;
        static constexpr s32 kStepX = 310, kStepY = 384, kGridY = 208;
        static constexpr Box kFilterPill{1136, 116, 280, 60};
        static constexpr Box kSortPill{1432, 116, 440, 60};

        static constexpr s32 kPanelX = 1232, kPanelRows = 10, kRowH = 72, kRowY = 212;
        static constexpr Box kGenrePill{1280, 128, 288, 60}, kRegionPill{1584, 128, 288, 60};
        static constexpr Box kClearButton{1280, 944, 288, 64}, kDoneButton{1584, 944, 288, 64};

        enum class Panel { None, Filters, Sort };
        enum class Sort { NameAsc, NameDesc, Newest, Oldest, Largest, Smallest, Count };
        struct Option { std::string value, label; s32 count = 0; };

        Source        source_;
        std::uint32_t revision_ = 0;
        std::string   listing_url_;

        std::vector<EntryRef> view_;   // folders first, then the filtered files
        s32  files_total_ = 0, files_shown_ = 0;
        s32  sel_ = 0, top_ = 0;       // selected item, first visible row
        motion::Glide scroll_;
        double shown_at_ = 0;           // when the current list appeared
        struct Position { std::string url; s32 sel, top; };
        std::vector<Position> parents_;  // where to land when leaving a folder

        Sort                  sort_ = Sort::Newest;
        std::set<std::string> genres_, regions_;  // "" = not specified

        Panel               panel_ = Panel::None;
        bool                panel_regions_ = false;
        std::vector<Option> options_;
        s32                 panel_sel_ = 0, panel_top_ = 0;

        void Rebuild(bool keep_item);
        void BuildOptions();
        void OpenPanel(Panel p);
        void SelectOption(s32 i);
        void ClearFilters();
        void Select(s32 i);
        void Activate(s32 i);
        void Back();
        void MessageAction();
        bool ShowsMessage() const;
        s32  FilterCount() const { return static_cast<s32>(genres_.size() + regions_.size()); }
        std::string TabName() const;
        static const char *SortKey(Sort s);
};

}
