#pragma once

#include <ui/Screen.hpp>

namespace pinx::ui {

class SettingsTab : public Screen {
    public:
        explicit SettingsTab(const Services &sv) : Screen(sv) {}

        void Draw(Canvas &c) override;
        void OnButton(u64 k) override;
        void OnTap(s32 x, s32 y) override;
        Hints GetHints() const override;

    private:
        enum Row : s32 { Language, GamesUrl, PortsUrl, Destination, About, Count };
        static constexpr Box RowBox(s32 i) { return {48, 200 + 124 * i, 1824, 112}; }

        s32 sel_ = 0;

        void Change(s32 row);
        void EditUrl(Source s);
};

}
