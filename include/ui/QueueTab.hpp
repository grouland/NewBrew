#pragma once

#include <map>

#include <ui/Screen.hpp>

namespace pinx::ui {

// The Downloads tab: what is running, what waits, what failed, what is done and
// the files left on the card.
class QueueTab : public Screen {
    public:
        explicit QueueTab(const Services &sv) : Screen(sv) {}

        void OnEnter() override;
        void Tick() override;
        void Draw(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        bool HasOverlay() const override { return dialog_.Open(); }
        void DrawOverlay(Canvas &c) override { dialog_.Draw(c); }
        EntryRef Ambient() const override { return !active_.empty() ? active_[Target()]->entry : ended_ ? ended_->entry : BestRated(*sv_.catalog); }
        float AmbientLevel() const override { return active_.empty() && !ended_ ? kCalmLight : 0.5f; }

    private:
        static constexpr s32 kCardH = 240, kCardStep = 256;
        static constexpr s32 kRowStep = 96, kRowH = 88;
        // The cards and rows, their text, and the column on the right.
        static constexpr s32 kTextX = 288, kSideW = 440;
        static s32 CardW()     { return theme::Right() - 520; }
        static s32 TextRight() { return theme::Right() - 496; }
        static s32 SideX()     { return theme::Right() - kSideW; }

        enum class Area { Card, Pills, Rows, Dark };

        std::vector<TransferRef> active_, rows_;
        static constexpr s32 kFiles = 3, kPillCount = 4;
        std::vector<SavedFile>   files_;
        std::size_t              counts_[kPillCount] = {};
        Dialog                   dialog_;
        s32  pill_ = 0;                   // waiting, failed, completed, files
        Area area_ = Area::Card;
        s32  card_ = 0, row_ = 0, top_ = 0;
        SpaceInfo sd_, nand_;
        s32  space_wait_ = 0;
        TransferRef ended_;               // the last one, still in the card while nothing else runs
        std::map<std::string, motion::Glide> lines_;  // where each bar is, by address
        s32  hold_ = 0;                   // frames ignoring Y after the list moved by itself

        s32 Cards() const { return active_.size() > 1 ? 2 : 1; }
        s32 PillsY() const { return 200 + kCardStep * Cards(); }
        s32 RowsY() const { return PillsY() + 76; }
        s32 VisibleRows() const { return (theme::Bottom() - RowsY() + 8) / kRowStep; }
        Box CardBox(s32 i) const { return {48, 200 + kCardStep * i, CardW(), kCardH}; }
        Box CancelBox(s32 i) const { return {TextRight() - 240, 224 + kCardStep * i, 240, 64}; }
        Box PillBox(s32 i) const { return {48 + 316 * i, PillsY(), 300, 60}; }
        Box RowBox(s32 i) const { return {48, RowsY() + kRowStep * i, CardW(), kRowH}; }

        // Turns the screen off while something runs.
        static Box DarkBox() { return {SideX(), 884, kSideW, 64}; }

        s32  Rows() const { return static_cast<s32>(pill_ == kFiles ? files_.size() : rows_.size()); }
        void Refresh();
        void LoadFiles() { files_ = sv_.queue->SavedFiles(); }
        const SavedFile *FileOfRow() const;  // of the focused row, when it is on the card
        void AskDelete();
        bool HasOptions() const;   // the item in focus
        void AskOptions();
        void AskFailed(const TransferRef &t);  // why, and what can be done
        void SetPill(s32 p);
        bool CanMove() const { return area_ == Area::Rows && pill_ == 0 && rows_.size() > 1; }
        s32  Target() const { return area_ == Area::Card ? card_ : 0; }
        TransferRef FocusedRow() const { return row_ < static_cast<s32>(rows_.size()) ? rows_[row_] : nullptr; }
        void CancelActive(s32 i);
        void DrawCard(Canvas &c, s32 i);
        void DrawLine(Canvas &c, s32 y, const Transfer &t, bool alive);
        void DrawRow(Canvas &c, const Transfer &t, const Box &b, s32 index);
        void DrawFile(Canvas &c, const SavedFile &f, const Box &b, s32 index);
        void DrawSide(Canvas &c);
        void DrawSpace(Canvas &c, s32 y, bool nand);
};

}
