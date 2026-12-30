#pragma once

#include <algorithm>

#include <ui/DetailsMetadata.hpp>
#include <ui/Screen.hpp>

namespace pinx::ui {

// Everything about one item, and the button that queues it. Shown over the tab
// it was opened from.
class DetailsTab : public Screen {
    public:
        explicit DetailsTab(const Services &sv) : Screen(sv) {}

        void Open(const EntryRef &entry);
        void Close();
        void StopMetadata() { metadata_lookup_.Stop(); }

        void Tick() override;
        void Draw(Canvas &c) override;
        bool HasOverlay() const override { return reading_ || !pickers_.empty() || gallery_; }
        void DrawOverlay(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override { return entry_; }
        float AmbientLevel() const override { return 0.65f; }

        // What is said of an item, and what can be done with it: also in a browser.
        enum class Choice { Editions, Sources, Dlcs, Updates };
        struct Row {
            EntryRef owner, file;
            std::vector<EntryRef> sources;
        };
        struct Action {
            std::string label;
            ButtonStyle style;
            enum { Queue, Update, SeeDownloads, None } what;
            TransferRef going = {};  // what fills the button
        };
        static Action ActionFor(const Services &sv, const Entry &e);
        static std::vector<Row> RowsOf(const EntryRef &entry, Choice kind, const Row *parent = nullptr);
        static bool SameEditions(const Entry &e);  // its options are only the same file in several stores
        // Label and value. |shown| is |e| with what is known about it from elsewhere.
        static std::vector<std::pair<std::string, std::string>> Facts(const Services &sv, const Entry &e, const Entry &shown);
        static Entry Present(const Entry &e, const DetailMetadataResult &found);
        static std::vector<std::string> Shots(const DetailMetadataResult &found, bool &online);
        static std::string ShotsFrom(const std::string &url, bool online);
        static bool Loading(const Services &sv, Source s);
        static bool ToNand(const Services &sv, const Entry &e);
        static TransferRef TransferFor(const Services &sv, const Row &row);
        // The two lines of a row: its name and state, and what sets it apart.
        struct RowText { std::string name, right, info; bool locked; };
        static RowText TextOf(const Services &sv, const Entry &e, const Row &row, Choice kind);

    private:
        static constexpr Box kBack{48, 112, 180, 56};
        static constexpr Box kGalleryButton{248, 112, 320, 56};
        static constexpr Box kGallery{240, 100, 1440, 900};
        static constexpr Box kScreenshot{384, 192, 1152, 648};
        static constexpr Box kPreviousShot{294, 476, 72, 80}, kNextShot{1554, 476, 72, 80};
        static constexpr Box kCloseGallery{1452, 890, 180, 60};
        static constexpr Box kCover{48, 184, 480, 480};
        static constexpr Box kAction{48, 696, 480, 84};
        static constexpr Box kDlcs{48, 804, 230, 60}, kUpdates{298, 804, 230, 60}, kOnlyOne{48, 804, 480, 60};
        static constexpr Box kReader{360, 60, 1200, 960};
        static constexpr s32 kTextX = 576;
        static s32 TextW()   { return theme::Right() - kTextX; }
        static constexpr s32 kScoreW = 180;  // on the right of the title
        // The first screenshots, at the end of the column of the text.
        static constexpr s32 kShots = 3, kShotGap = 24;
        static Box ShotBox(s32 i) { const s32 w = (TextW() - kShotGap * (kShots - 1)) / kShots; return {kTextX + (w + kShotGap) * i, theme::Bottom() - 250, w, w * 9 / 16}; }
        s32 TextEnd() const { return Shots() > 0 ? ShotBox(0).y - 24 : theme::Bottom() - 55; }
        static constexpr std::size_t kPageLines = 18;
        static constexpr std::size_t kMaxScreenshots = 6;

        enum class Focus { Action, Dlcs, Updates, Shots };
        struct Picker {
            Choice kind;
            std::vector<Row> rows;
            s32 selected = 0, top = 0;
        };

        // Rows grow the panel around the middle of the screen.
        static constexpr s32 kPickRows = 6, kPickStep = 104;
        s32 PickRows() const { return std::min(kPickRows, static_cast<s32>(pickers_.back().rows.size())); }
        Box PickPanel() const { const s32 h = 208 + std::max(1, PickRows()) * kPickStep; return {360, (1080 - h) / 2, 1200, h}; }
        Box PickRow(s32 i) const { return {408, PickPanel().y + 120 + i * kPickStep, 1104, 96}; }

        EntryRef  entry_;
        DetailsMetadata metadata_lookup_;
        std::optional<DetailMetadataResult> metadata_;
        std::optional<Entry> presentation_;
        std::vector<std::string> screenshots_;
        bool screenshots_online_ = false;
        bool gallery_ = false;
        s32 shot_ = 0, shot_at_ = 0;  // in the gallery, and the one with the focus on the page
        std::uint32_t revision_ = 0;
        double    opened_ = 0;
        Focus     focus_ = Focus::Action;
        std::vector<Picker> pickers_;
        std::size_t dlc_count_ = 0, update_count_ = 0;
        SpaceInfo space_;
        s32       space_wait_ = 0;
        bool      cut_     = false;  // something did not fit: the reader is available
        bool      reading_ = false;
        s32       page_ = 0, pages_ = 1;

        Action GetAction() const { return ActionFor(sv_, *entry_); }
        void Act();
        void TurnPage(s32 d) { page_ = std::max(0, std::min(page_ + d, pages_ - 1)); }
        bool ToNand() const { return ToNand(sv_, Target()); }
        const Entry &Target() const;
        const Entry &Presentation() const { return presentation_ ? *presentation_ : *entry_; }
        void RebuildPresentation();
        void UpdateScreenshots();
        void OpenGallery(s32 at = 0);
        s32  Shots() const { return std::min(kShots, static_cast<s32>(screenshots_.size())); }
        void DrawShots(Canvas &c);
        void CountAddOns();
        void CloseGallery();
        void MoveShot(s32 step);
        void DrawGallery(Canvas &c);
        void Queue(const EntryRef &e);
        bool HasAddOns() const { return dlc_count_ + update_count_ > 0; }
        Focus FirstAddOn() const { return dlc_count_ > 0 ? Focus::Dlcs : Focus::Updates; }
        // Empty without any of them.
        Box  AddOnBox(Focus which) const {
            if((which == Focus::Dlcs ? dlc_count_ : update_count_) == 0) return {};
            return dlc_count_ == 0 || update_count_ == 0 ? kOnlyOne : which == Focus::Dlcs ? kDlcs : kUpdates;
        }
        bool LoadingContent() const { return Loading(sv_, entry_->source); }
        std::string AddOnLabel(Focus button) const;
        void FixFocus();
        void ActivateFocus();
        std::vector<Row> MakeRows(Choice kind, const Row *parent = nullptr) const { return RowsOf(entry_, kind, parent); }
        void OpenPicker(Choice kind, const Row *parent = nullptr);
        void ClosePicker();
        void RefreshPickers();
        static void KeepInView(Picker &p);
        TransferRef TransferFor(const Row &row) const { return TransferFor(sv_, row); }
        void MovePick(s32 d);
        void Choose();
        void DrawPicker(Canvas &c);
        std::string FullText() const;
        // What the store says is new or, without that, its notes; with the name of each.
        std::pair<const char *, const std::string &> Notes() const;
        static bool IsHere(const Services &sv, const Entry &e, const Entry &update);  // the console already has it, or a later one
};

}
