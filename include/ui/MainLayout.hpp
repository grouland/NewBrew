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
#include <ui/UpdateStore.hpp>
#include <ui/WebPanel.hpp>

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
    UpdateStore      updates_;
    pinx::app::Updater updater_;
    WebPanel         web_;
    pinx::app::Updater::State update_seen_ = pinx::app::Updater::State::Idle;
    std::array<std::unique_ptr<Screen>, kTabCount> tabs_;
    std::unique_ptr<DetailsTab> details_;
    Canvas::Ref      canvas_;
    // Under the titles, the first ones have their name and the others are only icons; in the
    // side menu they are the two groups.
    static constexpr s32 kLabeled = 5;
    std::array<Box, kTabCount> tab_box_;  // as last drawn, in either style

    // Side menu: a rail with the icons that opens over the page, with the names.
    static constexpr s32 kRailW = 80, kMenuW = 368, kMenuTop = 100;  // the logo, above kMenuTop
    static constexpr s32 kArrow = 36;  // round button on the edge, beside the logo
    static constexpr s32 MenuY(s32 i) { return i < kLabeled ? 120 + 76 * i : 840 + 76 * (i - kLabeled); }
    bool menu_open_ = false;
    s32  menu_at_ = 0;  // the tab in focus while it is open
    motion::Glide pill_y_;

    // Under the logo while a new version of the app waits. In the open menu it takes the
    // focus above the first tab.
    static constexpr s32 kOnUpdate = -1;  // in |menu_at_|
    Box update_box_;                      // as last drawn
    std::string update_version_;          // the one found

    // The hints of the footer, as last drawn: touching one is the same as its button.
    std::vector<std::pair<Box, u64>> footer_;

    Tab  tab_ = Tab::Discover, previous_ = Tab::Discover;
    bool in_details_ = false;
    bool exit_open_ = false, exit_yes_ = false, closing_ = false, restored_ = false;
    EntryRef launch_;  // the exit dialog is about starting this game
    bool update_ = false;  // or about changing the version of the app

    // Said one at a time once the app has opened: the last session, a new version.
    struct Notice {
        std::string text, detail = {};  // the detail goes under it, in |color|
        Canvas::Color color = theme::kText2;
        bool update = false;  // about a new version of the app: larger, and touching it is the button
    };
    std::vector<Notice> notices_;
    int  frames_ = 0;             // since it opened, while that matters
    bool told_updates_ = false;   // that some of what is installed has a newer version
    bool updating_ = false;       // some of it was on the way: the end of the last one is told
    bool update_stays_ = false;   // the last update did not change this app: not again by itself
    bool update_refused_ = false; // the user canceled the automatic download
    bool update_again_ = false;  // looks again once what was going on has stopped
    Notice      toast_;
    double      toast_start_ = -100;
    // What needs to be read stays longer.
    double      ToastTime() const { return toast_.update ? 10 : toast_.detail.empty() ? 3 : 7; }
    Box         toast_box_;  // as last drawn

    // Left side of the footer: what is going on with the stores.
    bool        was_busy_ = false;
    double      busy_since_ = -100, rested_at_ = -100;
    std::size_t refreshed_ = 0;  // stores of the last time
    motion::Glide status_bar_;

    // Movement
    double      page_start_ = 0, overlay_start_ = 0, exit_start_ = 0;
    float       page_dx_ = 0, page_dy_ = 0;
    bool        overlay_shown_ = false;
    std::string light_, old_light_, next_light_;  // covers behind everything
    double      light_start_ = -100, next_light_start_ = 0;
    float       light_level_ = 0.5f;
    motion::Glide pill_x_, pill_w_, counter_;

    // Touch: one tap when the finger leaves, or whole drag steps on the way.
    bool touching_ = false, dragged_ = false;
    s32  touch_x0_ = 0, touch_y0_ = 0, touch_x_ = 0, touch_y_ = 0;
    s32  step_x_ = 0, step_y_ = 0;
    u64  repeat_key_ = 0;
    s32  repeat_frames_ = 0;

    bool dark_ = false;      // the screen is off
    bool released_ = true;   // what turned it off or on is no longer held
    int  awake_ = 0;         // frames since something runs
    bool fast_ = false;      // the processor is faster and the GPU slower
    bool behind_ = false;    // it also runs behind the HOME menu and the lock screen
    double used_at_ = 0;     // the last time something was pressed or touched

    // Shell
    void GoTo(Tab tab) override;
    void GoBack() override { GoTo(previous_); }
    void OpenDetails(const EntryRef &entry) override;
    void CloseDetails() override;
    void Launch(const EntryRef &title) override;
    void ApplyUpdate() override;
    void TurnScreenOff() override { SetDark(true); }
    void Toast(const std::string &text) override { Show({text}); }
    void Show(Notice notice);
    void LanguageChanged() override;
    void OpenStores(Source tab) override;
    void StoresChanged() override;

    std::unique_ptr<Screen> &At(Tab tab) { return tabs_[static_cast<s32>(tab)]; }
    Screen &Current() { return in_details_ ? static_cast<Screen &>(*details_) : *At(tab_); }

    void OnInput(u64 kd, u64 kh, pu::ui::TouchPoint tp);
    void OnButtons(u64 k);
    void OnMenu(u64 k);
    void OnTap(s32 x, s32 y);
    void OnTouch(const pu::ui::TouchPoint &tp);
    u64  Repeated(u64 kd, u64 kh);
    Services Shared();
    bool Side() const;  // the style chosen in Settings
    void ToggleMenu();
    void WatchUpdate();
    void OpenUpdate();
    void WatchInstalled();
    void SetDark(bool on);
    bool Darkness(bool pressed);
    void KeepAwake();
    void Hurry(bool on);
    void AskExit();
    void Exit();
    void ExitOrLaunch();
    void StartGame(const EntryRef &title);

    void Draw(Canvas &c);
    void Enter(float dx, float dy);
    void DrawAmbient(Canvas &c);
    void DrawToast(Canvas &c);
    void DrawBattery(Canvas &c, s32 x, s32 y);
    void DrawHeader(Canvas &c);
    void DrawMenu(Canvas &c, float open);
    Canvas::Color TabColor(Canvas &c, s32 i);
    void DrawPending(Canvas &c, s32 x, s32 y);
    bool UpdateWaits() const;
    void DrawLogo(Canvas &c, s32 x, s32 y, s32 size);
    void DrawUpdateButton(Canvas &c, const Box &b, const std::string &label, float shown);
    void DrawFooter(Canvas &c);
    void DrawStatus(Canvas &c, s32 x, s32 right);
    void DrawExit(Canvas &c);
};

} // namespace pinx::ui
