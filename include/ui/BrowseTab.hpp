#pragma once

#include <set>
#include <string>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// The grid of one catalog, with folders, search, filters and sorting. The app has
// three: Games, Ports and Homebrew.
class BrowseTab : public Screen {
    public:
        BrowseTab(const Services &sv, Source source) : Screen(sv), source_(source) {}

        void OnEnter() override { bar_.Leave(); }
        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return panel_.Open(); }
        void DrawOverlay(Canvas &c) override { panel_.Draw(c); }
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return sel_ < static_cast<s32>(view_.size()) ? view_[sel_] : nullptr; }

    private:
        static constexpr s32 kCols = Grid::kCols, kRows = Grid::kRows, kGridY = Grid::kY;

        enum Page : s32 { Genres, Regions, Order };  // of the panel

        Source        source_;
        std::uint32_t revision_ = 0;
        std::string   listing_url_;

        std::vector<EntryRef> view_;   // folders first, then the filtered files
        s32  files_total_ = 0, files_shown_ = 0;
        s32  sel_ = 0, top_ = 0;       // selected item, first visible row
        bool touched_ = false;         // the user already moved in this list
        motion::Glide scroll_;
        double shown_at_ = 0;           // when the current list appeared
        struct Position { std::string url; s32 sel, top; std::string text; };
        std::vector<Position> parents_;  // where to land when leaving a folder

        SortBy                sort_ = SortBy::Newest;
        std::set<std::string> genres_, regions_;  // "" = not specified

        GridBar                  bar_;
        FilterPanel              panel_;
        std::vector<std::string> values_[2];  // genres and regions, in the order of the panel

        void Rebuild(bool keep_item);
        void OpenPanel();
        std::vector<FilterPanel::Page> MakePages();
        void Pick(s32 page, s32 i);
        void ClearFilters();
        void ClearAll();  // the filters and the text
        void OnBar(GridBar::Action a);
        void Select(s32 i);
        void Activate(s32 i);
        void Back();
        void MessageAction();
        bool ShowsMessage() const;
        s32  FilterCount() const { return static_cast<s32>(genres_.size() + regions_.size()); }
        bool Narrowed() const { return FilterCount() > 0 || !bar_.Text().empty(); }
        bool HasBar() const { return !view_.empty() || (sv_.catalog->Current(source_).state == CatalogStore::State::Ready && Narrowed()); }
};

}
