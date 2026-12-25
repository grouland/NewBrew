#pragma once

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <pu/Plutonium>

#include <ui/Canvas.hpp>
#include <ui/DetailsTab.hpp>
#include <ui/LibraryStore.hpp>
#include <ui/Screen.hpp>

namespace pinx::ui {

class MainApplication;

// Frame of the app: header, footer, notice and exit dialog. Owns the screens
// and the data behind them, moves between tabs, and is the only place that
// reads buttons and touch.
class MainLayout : public pu::ui::Layout, private Shell {
public:
    PU_SMART_CTOR(MainLayout)
    explicit MainLayout(MainApplication *app);

private:
    static constexpr s32 kTabCount = static_cast<s32>(Tab::Count);
    static constexpr Box kDialog{560, 380, 800, 320};
    static constexpr Box kExitYes{608, 596, 336, 72}, kExitNo{976, 596, 336, 72};

    MainApplication *app_;
    CatalogStore     catalog_;
    CoverStore       covers_;
    TransferQueue    queue_;
    LibraryStore     library_;
    pinx::app::Updater updater_;
    pinx::app::Updater::State update_seen_ = pinx::app::Updater::State::Idle;
    std::array<std::unique_ptr<Screen>, kTabCount> tabs_;
    std::unique_ptr<DetailsTab> details_;
    Canvas::Ref      canvas_;
    // The labeled ones, first, follow the width of their text on every frame; the others are icons.
    static constexpr s32 kLabeled = 5;
    std::array<Box, kTabCount> tab_box_ = {{{}, {}, {}, {}, {}, {1608, 18, 64, 60}, {1688, 18, 112, 60}, {1808, 18, 64, 60}}};

    // The hints of the footer, as last drawn: touching one is the same as its button.
    std::vector<std::pair<Box, u64>> footer_;

    Tab  tab_ = Tab::Discover, previous_ = Tab::Discover;
    bool in_details_ = false;
    bool exit_open_ = false, exit_yes_ = false, closing_ = false, restored_ = false;
    EntryRef launch_;  // the exit dialog is about starting this game
    bool update_ = false;  // or about changing the version of the app

    // Said one at a time once the app has opened: the last session, a new version.
    std::vector<std::string> notices_;
    int  frames_ = 0;             // since it opened, while that matters
    bool update_stays_ = false;   // the last update did not change this app: not again by itself
    bool update_refused_ = false; // the user canceled the automatic download
    std::string toast_;
    double      toast_start_ = -100;

    // Movement
    double      page_start_ = 0, overlay_start_ = 0, exit_start_ = 0;
    float       page_dx_ = 0, page_dy_ = 0;
    bool        overlay_shown_ = false;
    std::string light_, old_light_, next_light_;  // covers behind everything
    double      light_start_ = -100, next_light_start_ = 0;
    float       light_level_ = 0.5f;
    motion::Glide pill_x_, pill_w_;

    // Touch: one tap when the finger leaves, or whole drag steps on the way.
    bool touching_ = false, dragged_ = false;
    s32  touch_x0_ = 0, touch_y0_ = 0, touch_x_ = 0, touch_y_ = 0;
    s32  step_x_ = 0, step_y_ = 0;
    u64  repeat_key_ = 0;
    s32  repeat_frames_ = 0;

    // Shell
    void GoTo(Tab tab) override;
    void GoBack() override { GoTo(previous_); }
    void OpenDetails(const EntryRef &entry) override;
    void CloseDetails() override;
    void Launch(const EntryRef &title) override;
    void ApplyUpdate() override;
    void Toast(const std::string &text) override;
    void LanguageChanged() override;

    std::unique_ptr<Screen> &At(Tab tab) { return tabs_[static_cast<s32>(tab)]; }
    Screen &Current() { return in_details_ ? static_cast<Screen &>(*details_) : *At(tab_); }

    void OnInput(u64 kd, u64 kh, pu::ui::TouchPoint tp);
    void OnButtons(u64 k);
    void OnTap(s32 x, s32 y);
    void OnTouch(const pu::ui::TouchPoint &tp);
    u64  Repeated(u64 kd, u64 kh);
    Services Shared();
    void WatchUpdate();
    void AskExit();
    void Exit();
    void ExitOrLaunch();
    void StartGame(const EntryRef &title);

    void Draw(Canvas &c);
    void Enter(float dx, float dy);
    void DrawAmbient(Canvas &c);
    void DrawToast(Canvas &c);
    void DrawHeader(Canvas &c);
    void DrawFooter(Canvas &c);
    void DrawExit(Canvas &c);
};

} // namespace pinx::ui
