#pragma once

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// Search over everything the catalogs have loaded, by text or by genre.
class SearchTab : public Screen {
    public:
        explicit SearchTab(const Services &sv) : Screen(sv) {}

        void Tick() override;
        void Draw(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        void OnDrag(s32 dx, s32 dy) override;
        Hints GetHints() const override;
        EntryRef Ambient() const override {
            return mode_ != Mode::Start && focus_ >= 0 && focus_ < kSourceCount && !rails_[focus_].items.empty() ? rails_[focus_].items[rails_[focus_].sel] : nullptr;
        }

    private:
        static Box FieldBox() { return {48, 120, theme::Right() - 48, 80}; }
        static constexpr s32 kCols = 4, kMaxGenres = 24;
        static Box GenreBox(s32 i) { const s32 w = (theme::Right() - 120) / kCols; return {48 + (w + 24) * (i % kCols), 300 + 112 * (i / kCols), w, 96}; }
        static Box ClearBox() { return {theme::Right() - 184, 132, 152, 56}; }  // in the field, with something to clear
        // Two rows fit; the third comes up with the focus.
        static constexpr s32 kRailY = 232, kRailStep = 372;
        static constexpr s32 kOnField = -1, kOnClear = -2;

        enum class Mode { Start, Text, Genre };
        struct GenreCount { std::string name; s32 count; };

        std::array<std::uint32_t, kSourceCount> revisions_{};
        Mode          mode_ = Mode::Start;
        std::string   query_;                 // typed text or genre name
        std::vector<GenreCount> genres_;
        Rail          rails_[kSourceCount];   // one for each tab
        motion::Glide scroll_;
        s32           focus_ = kOnField;      // or kOnClear; else genre or row index

        void Type();
        void Show(Mode mode, const std::string &query);
        void Run();
        void Clear() { mode_ = Mode::Start; query_.clear(); focus_ = kOnField; }
        bool Nothing() const { return mode_ != Mode::Start && std::all_of(std::begin(rails_), std::end(rails_), [](const Rail &r) { return r.items.empty(); }); }
        s32  FirstRail() const { return std::clamp(focus_ - 1, 0, kSourceCount - 2); }
        s32  NextRail(s32 from, s32 d) const;
};

}
