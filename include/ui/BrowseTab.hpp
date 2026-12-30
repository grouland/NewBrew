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

        void OnEnter() override { bar_.Leave(); on_other_ = false; }
        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return panel_.Open(); }
        void DrawOverlay(Canvas &c) override { panel_.Draw(c); }
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return sel_ < static_cast<s32>(view_.size()) ? view_[sel_] : nullptr; }

        static constexpr s32 kBands = 5;  // of the score; the last one is of what has none
        static s32 BandOf(const Entry &e) { return e.score >= 90 ? 0 : e.score >= 75 ? 1 : e.score >= 50 ? 2 : e.score > 0 ? 3 : 4; }

        // How the list of a tab opens.
        static SortBy FirstOrder(Source s) { return s == Source::Homebrew ? SortBy::Newest : SortBy::BestRated; }

    private:
        static constexpr s32 kCols = Grid::kCols, kRows = Grid::kRows, kGridY = Grid::kY;

        enum Page : s32 { Genres, Regions, Scores, Order };  // of the panel
        // No homebrew is reviewed: without the page of the scores, the order takes its place.
        bool Rated() const { return source_ != Source::Homebrew; }
        Page PageAt(s32 i) const { return i == Scores && !Rated() ? Order : static_cast<Page>(i); }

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

        SortBy                sort_ = FirstOrder(source_);
        std::set<std::string> genres_, regions_;  // "" = not specified
        std::set<s32>         bands_;             // see BandOf()

        bool on_other_ = false;                   // the focus is on the second button of the message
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
        bool Failed() const { return ShowsMessage() && sv_.catalog->Current(source_).state == CatalogStore::State::Error; }
        bool ShowsMessage() const;
        s32  FilterCount() const { return static_cast<s32>(genres_.size() + regions_.size() + bands_.size()); }
        bool Narrowed() const { return FilterCount() > 0 || !bar_.Text().empty(); }
        bool HasBar() const { return !view_.empty() || (sv_.catalog->Current(source_).state == CatalogStore::State::Ready && Narrowed()); }
};

}
