#pragma once

#include <string>
#include <vector>

#include <ui/Screen.hpp>

namespace pinx::ui {

// Search over everything both catalogs have loaded, by text or by genre.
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
            return mode_ != Mode::Start && focus_ >= 0 && focus_ < 2 && !rails_[focus_].items.empty() ? rails_[focus_].items[rails_[focus_].sel] : nullptr;
        }

    private:
        static constexpr Box kField{48, 120, 1824, 80};
        static constexpr s32 kCols = 4, kMaxGenres = 24;
        static constexpr Box GenreBox(s32 i) { return {48 + 462 * (i % kCols), 300 + 112 * (i / kCols), 438, 96}; }
        static constexpr s32 RailY(s32 i) { return 232 + 372 * i; }

        enum class Mode { Start, Text, Genre };
        struct GenreCount { std::string name; s32 count; };

        std::uint32_t revisions_[2] = {};
        Mode          mode_ = Mode::Start;
        std::string   query_;                 // typed text or genre name
        std::vector<GenreCount> genres_;
        Rail          rails_[2];              // games, ports
        s32           focus_ = -1;            // -1 field; else genre or row index

        void Type();
        void Show(Mode mode, const std::string &query);
        void Run();
        void Clear() { mode_ = Mode::Start; query_.clear(); focus_ = -1; }
        bool Nothing() const { return mode_ != Mode::Start && rails_[0].items.empty() && rails_[1].items.empty(); }
        s32  NextRail(s32 from, s32 d) const;
};

}
