#pragma once

#include <string>
#include <vector>

#include <ui/LibraryStore.hpp>
#include <ui/Screen.hpp>

namespace pinx::ui {

// The My games tab: what is installed on the console, to be started or uninstalled.
class LibraryTab : public Screen {
    public:
        explicit LibraryTab(const Services &sv) : Screen(sv) {}

        void OnEnter() override;
        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return dialog_.Open(); }
        void DrawOverlay(Canvas &c) override { dialog_.Draw(c); }
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return view_.empty() ? nullptr : view_[sel_].entry; }

    private:
        // The same grid of the catalogs.
        static constexpr s32 kCols = 6, kRows = 2, kCell = 274;
        static constexpr s32 kStepX = 310, kStepY = 384, kGridY = 208;
        static constexpr Box kSortPill{1432, 116, 440, 60};

        std::vector<Title> view_;
        std::uint32_t revision_ = 0;
        std::size_t   installed_ = 0;     // finished installations already seen
        std::uint64_t total_ = 0;
        bool   by_size_ = false;
        s32    sel_ = 0, top_ = 0;
        double shown_at_ = 0;
        motion::Glide scroll_;
        Dialog dialog_;

        void Rebuild();
        void Sort();
        void Select(s32 i);
        void Play();
        void ShowOptions();
        void AskRemove();
        bool ShowsMessage() const { return sv_.library->GetState() != LibraryStore::State::Loading && view_.empty(); }
};

}
