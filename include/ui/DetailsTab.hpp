#pragma once

#include <ui/Screen.hpp>

namespace pinx::ui {

// Everything about one item, and the button that queues it. Shown over the tab
// it was opened from.
class DetailsTab : public Screen {
    public:
        explicit DetailsTab(const Services &sv) : Screen(sv) {}

        void Open(const EntryRef &entry);

        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return reading_; }
        void DrawOverlay(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;

    private:
        static constexpr Box kBack{48, 112, 180, 56};
        static constexpr Box kCover{48, 184, 480, 480};
        static constexpr Box kAction{48, 696, 480, 84};
        static constexpr Box kReader{360, 60, 1200, 960};
        static constexpr s32 kTextX = 576, kTextW = 1296, kTextEnd = 961;
        static constexpr std::size_t kPageLines = 18;

        EntryRef  entry_;
        SpaceInfo space_;
        s32       space_wait_ = 0;
        bool      cut_     = false;  // something did not fit: the reader is available
        bool      reading_ = false;
        s32       page_ = 0, pages_ = 1;

        struct Action { std::string label; ButtonStyle style; enum { Queue, SeeDownloads, None } what; };
        Action GetAction() const;
        void Act();
        void TurnPage(s32 d) { page_ = std::max(0, std::min(page_ + d, pages_ - 1)); }
        bool ToNand() const;
        std::string FullText() const;
};

}
