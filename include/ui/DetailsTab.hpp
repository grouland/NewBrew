#pragma once

#include <algorithm>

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
        bool HasOverlay() const override { return reading_ || picking_; }
        void DrawOverlay(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return entry_; }
        float AmbientLevel() const override { return 0.65f; }

    private:
        static constexpr Box kBack{48, 112, 180, 56};
        static constexpr Box kCover{48, 184, 480, 480};
        static constexpr Box kAction{48, 696, 480, 84};
        static constexpr Box kReader{360, 60, 1200, 960};
        static constexpr s32 kTextX = 576, kTextW = 1296, kTextEnd = 961;
        static constexpr std::size_t kPageLines = 18;

        // Choice of catalog: rows grow the panel around the middle of the screen.
        static constexpr s32 kPickRows = 6, kPickStep = 104;
        s32 PickRows() const { return std::min(kPickRows, static_cast<s32>(entry_->options.size())); }
        Box PickPanel() const { const s32 h = 208 + PickRows() * kPickStep; return {360, (1080 - h) / 2, 1200, h}; }
        Box PickRow(s32 i) const { return {408, PickPanel().y + 120 + i * kPickStep, 1104, 96}; }

        EntryRef  entry_;
        std::uint32_t revision_ = 0;
        double    opened_ = 0;
        bool      picking_ = false;
        s32       pick_ = 0, pick_top_ = 0;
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
        const Entry &Target() const { return picking_ ? *entry_->options[pick_] : *entry_; }
        void Queue(const EntryRef &e);
        void OpenPicker();
        void MovePick(s32 d);
        void Choose();
        void DrawPicker(Canvas &c);
        std::string FullText() const;
};

}
