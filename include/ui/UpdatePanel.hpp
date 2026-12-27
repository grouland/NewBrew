#pragma once

#include <vector>

#include <ui/Screen.hpp>
#include <ui/UpdateStore.hpp>

namespace pinx::ui {

// Over a screen: what has a newer version in the stores, to update all at once or one by
// one. Discover and Installed open the same one.
class UpdatePanel {
    public:
        explicit UpdatePanel(const Services &sv) : sv_(sv) {}

        bool Open() const { return open_ || dialog_.Open(); }
        void Show();
        void Close() { open_ = false; dialog_.Close(); }
        void StartAll();  // also without showing it; asks first when there may be no room
        void Tick();
        void OnButton(u64 k);
        void OnTap(s32 x, s32 y);
        void OnDrag(s32 dy);
        void Draw(Canvas &c);

        // What is going on with |u|: "Queued", "Downloading 43%"...; "" when nothing is.
        static std::string Situation(const Services &sv, const UpdateStore::Update &u);

    private:
        // Rows grow the panel around the middle of the screen, as the choices of Details.
        static constexpr s32 kRows = 6, kStep = 104;
        s32 Count() const { return static_cast<s32>(sv_.updates->All().size()); }
        s32 Rows() const { return std::min(kRows, Count()); }
        Box Area() const { const s32 h = 324 + std::max(1, Rows()) * kStep; return {360, (theme::kScreenH - h) / 2, 1200, h}; }
        Box Row(s32 i) const { return {408, Area().y + 164 + i * kStep, 1104, 96}; }
        Box All() const { const Box a = Area(); return {408, a.y + a.h - 136, 460, 72}; }
        Box Done() const { const Box a = Area(); return {892, a.y + a.h - 136, 300, 72}; }
        enum Focus : s32 { OnAll, OnDone, OnRows };

        Services    sv_;
        bool        open_ = false;
        Focus       focus_ = OnAll;
        s32         sel_ = 0, top_ = 0;
        std::string at_;            // key of the row in focus: the list changes by itself
        s32         hold_ = 0;      // frames ignoring A after it did
        std::uint32_t revision_ = 0;
        Dialog      dialog_;

        void Select(s32 i);
        void Act();
        void Options();
};

}
