#pragma once

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

#include <ui/LibraryStore.hpp>
#include <ui/Screen.hpp>

namespace pinx::ui {

// The Installed tab: the titles of the console and the homebrew on the card, to be
// started or uninstalled.
class LibraryTab : public Screen {
    public:
        explicit LibraryTab(const Services &sv) : Screen(sv) { kinds_.fill(true); }

        void OnEnter() override;
        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return dialog_.Open() || panel_.Open(); }
        void DrawOverlay(Canvas &c) override { if(panel_.Open()) panel_.Draw(c); else dialog_.Draw(c); }
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return view_.empty() ? nullptr : view_[sel_].title.entry; }

    private:
        // The same grid of the catalogs.
        static constexpr s32 kCols = 6, kRows = 2, kCell = 274;
        static constexpr s32 kStepX = 310, kStepY = 384, kGridY = 208;

        enum Page : s32 { Kinds, Order };  // of the panel
        struct Item { Title title; Source kind; };

        std::vector<Item> all_, view_;     // everything, and what the filters leave
        std::uint32_t revision_ = 0;
        std::array<std::uint32_t, kSourceCount>    catalogs_{};  // revisions already seen
        std::unordered_map<std::uint64_t, Source>  known_;       // tab of each title of the catalogs
        std::size_t   installed_ = 0;      // finished installations already seen
        std::uint64_t shown_size_ = 0;
        std::array<bool, kSourceCount> kinds_;  // what to show
        SortBy sort_ = SortBy::Newest;
        s32    sel_ = 0, top_ = 0;
        double shown_at_ = 0;
        motion::Glide scroll_;
        GridBar       bar_;
        FilterPanel   panel_;
        Dialog        dialog_;

        void   ReadCatalogs();
        Source KindOf(const Title &t) const;
        std::uint64_t When(const Title &t) const;
        void   Rebuild();  // reads the library again
        void   Filter();   // what is shown, keeping the focus on the same item
        void   Restart();  // the same from the top
        void   OpenPanel();
        std::vector<FilterPanel::Page> MakePages() const;
        void   OnBar(GridBar::Action a);
        void   Select(s32 i);
        bool   SelectTitle(const Entry &e);  // false when it is not shown any more
        bool   Busy(const Entry &e) const;  // an installation may be touching it
        void   Play();
        void   ShowOptions();
        void   AskRemove();
        void   MessageAction();
        s32    KindCount() const { return static_cast<s32>(std::count(kinds_.begin(), kinds_.end(), true)); }
        bool   ShowsMessage() const { return view_.empty() && (!all_.empty() || sv_.library->GetState() != LibraryStore::State::Loading); }
};

}
