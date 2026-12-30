#pragma once

#include <array>
#include <vector>

#include <ui/Screen.hpp>
#include <ui/UpdatePanel.hpp>

namespace pinx::ui {

// What Discover shows of the lists of items it gets, one for each tab.
struct Showcase {
    struct Row {
        std::string key, arg;         // of the text of its title; without a key, |arg| is the title
        std::vector<EntryRef> items;  // the first ones
        s32 total = 0;
    };
    static constexpr std::size_t kHighlights = 5, kMinItems = 4, kRowItems = 24, kFewGenres = 7;
    std::vector<EntryRef> highlights;
    std::vector<Row>      rows;

    static constexpr SortBy kFirstOrder = SortBy::BestRated;

    // |order|: of the rows, except the ones that are about an order themselves.
    Showcase(std::array<std::vector<EntryRef>, kSourceCount> lists, SortBy order);
};

// Opening screen: a highlight, its short list, and rows built from what the
// catalogs really contain. When something installed has a newer version, that is the
// first highlight, with the button that updates everything.
class DiscoverTab : public Screen {
    public:
        explicit DiscoverTab(const Services &sv) : Screen(sv), updates_(sv) {}

        void Tick() override;
        void Draw(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        bool HasOverlay() const override { return panel_.Open() || updates_.Open(); }
        void DrawOverlay(Canvas &c) override { if(updates_.Open()) updates_.Draw(c); else panel_.Draw(c); }
        void OnEnter() override;
        EntryRef Ambient() const override;
        float AmbientLevel() const override { return stay_top_ ? 0.65f : 0.5f; }

    private:
        static constexpr std::size_t kHighlights = Showcase::kHighlights;
        // The highlight takes the height that the page has to spare.
        static s32 PanelH()    { return theme::Bottom() - 496; }
        static Box PanelBox()  { return {48, 120, theme::Right() - 488, PanelH()}; }
        static Box ButtonBox() { return {96, PanelH() + 16, 300, 72}; }
        static Box SeeBox()    { return {412, PanelH() + 16, 240, 72}; }  // the list of updates
        static s32 TopRailY()  { return PanelH() + 152; }
        static Box ListBox(s32 i) { const s32 h = (PanelH() - 40) / 5; return {theme::Right() - 416, 120 + (h + 10) * i, 416, h}; }
        static constexpr s32 RailY(s32 i) { return 120 + 372 * i; }

        static constexpr double kSlideTime = 7;  // seconds of each highlight

        enum class Area { Button, List, Rails };

        std::array<std::uint32_t, kSourceCount> revisions_{};
        std::vector<EntryRef> highlights_;
        std::vector<Rail>     rails_;
        s32  shown_ = 0;              // highlight on display: see Offers()
        Area area_  = Area::Button;
        s32  rail_  = 0;              // focused row
        bool stay_top_ = true;        // highlight visible; false: rows only

        // The highlight changes by itself while the button has the focus.
        double   slide_ = 0, last_tick_ = -1;
        EntryRef art_, old_art_;
        bool     art_offer_ = false, old_offer_ = false;  // it was the one of the updates
        double   art_start_ = -100;
        motion::Glide scroll_;        // y of the first row

        FilterPanel   panel_;
        UpdatePanel   updates_;
        bool          offered_ = false;  // the first highlight is the one of the updates
        bool          touched_ = false;  // the user has already done something here
        bool          on_see_ = false;   // the focus is on its second button
        bool          on_other_ = false; // the focus is on the second button of the message
        s32           hold_ = 0;         // frames ignoring A after it came in by itself

        // The highlights, after the one of the updates when there is one. That has no entry.
        s32      Slides() const { return std::min(static_cast<s32>(kHighlights), static_cast<s32>(highlights_.size()) + (offered_ ? 1 : 0)); }
        bool     Offers(s32 i) const { return offered_ && i == 0; }
        EntryRef Slide(s32 i) const { return Offers(i) ? nullptr : highlights_[static_cast<std::size_t>(i - (offered_ ? 1 : 0))]; }
        void     WatchUpdates();
        void     OpenSlide();
        void     DrawOffer(Canvas &c);
        void     DrawHighlight(Canvas &c, const Entry &e);

        s32  Showing() const;  // 0 everything, else 1 + the tab
        bool Shows(Source s) const { const s32 i = Showing(); return i == 0 || i == 1 + static_cast<s32>(s); }
        // Shown and with a store: one that is not shown counts as not there.
        bool InUse(Source s) const { return Shows(s) && sv_.catalog->Current(s).state != CatalogStore::State::NoSource; }
        void Show(s32 i);
        SortBy Order() const { return ParseSort(sv_.config->discover_order, Showcase::kFirstOrder); }
        void SetOrder(SortBy by);
        void Restart();  // another choice in the panel: from the top
        void OpenPanel();
        void Rebuild();
        void DrawArt(Canvas &c, const Entry &e, float alpha, bool only_light);
        void DrawTop(Canvas &c);
        bool Loading() const;
        void ToTop();
        s32  FirstRail() const { return std::max(0, rail_ - 1); }
        void MessageAction();
        std::optional<Source> Failed() const;  // the first shown that did not open
        bool CanFilter() const;                // there is, or there may be, something to filter
};

}
