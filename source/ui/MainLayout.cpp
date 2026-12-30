#include <ui/MainLayout.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <utility>

#include <app/I18n.hpp>
#include <catalog/GameMetadata.hpp>
#include <ui/BrowseTab.hpp>
#include <ui/DiscoverTab.hpp>
#include <ui/LibraryTab.hpp>
#include <ui/MainApplication.hpp>
#include <ui/QueueTab.hpp>
#include <ui/SearchTab.hpp>
#include <ui/SettingsTab.hpp>
#include <ui/TestInput.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

namespace {

constexpr s32 kDragStep = 200, kTapSlack = 24;
constexpr double kUpdatedTime = 4;
constexpr s32 kLowBattery = 15;  // percent; the page has the same
constexpr int kSettled = 30;  // frames
constexpr s32 kRepeatDelay = 24, kRepeatEvery = 6;
constexpr const char *kLabels[] = {"nav.discover", "nav.games", "nav.ports", "nav.homebrew", "nav.library", "nav.search", "nav.downloads", "nav.settings"};
constexpr Icon kIcons[] = {Icon::Discover, Icon::Games, Icon::Ports, Icon::Homebrew, Icon::Library, Icon::Search, Icon::Downloads, Icon::Settings};
constexpr u64 kArrows = key::Up | key::Down | key::Left | key::Right;

// Both sticks count as the D-pad.
u64 JoinSticks(u64 k) {
    if(k & (HidNpadButton_StickLUp    | HidNpadButton_StickRUp))    k |= key::Up;
    if(k & (HidNpadButton_StickLDown  | HidNpadButton_StickRDown))  k |= key::Down;
    if(k & (HidNpadButton_StickLLeft  | HidNpadButton_StickRLeft))  k |= key::Left;
    if(k & (HidNpadButton_StickLRight | HidNpadButton_StickRRight)) k |= key::Right;
    return k;
}

// How long without a touch, in seconds, until the screen goes off while the page is on.
double DarkAfter() {
#ifdef PNX_TEST_INPUT
    static const bool soon = std::ifstream("sdmc:/switch/NewBrew/teste_escuro.txt").good();
    if(soon) return 6;
#endif
    return 300;
}

// The button of a glyph of the footer; 0 for what is not one.
u64 KeyOf(const std::string &g) {
    static const std::pair<const char *, u64> kKeys[] = {
        {glyph::A, key::A}, {glyph::B, key::B}, {glyph::X, key::X}, {glyph::Y, key::Y}, {glyph::ZL, key::ZL}, {glyph::ZR, key::ZR},
        {glyph::L, HidNpadButton_L}, {glyph::R, HidNpadButton_R}, {glyph::Plus, HidNpadButton_Plus}, {glyph::Minus, HidNpadButton_Minus},
        {glyph::StickL, HidNpadButton_StickL}, {glyph::StickR, HidNpadButton_StickR}};
    for(const auto &[text, k] : kKeys) if(g == text) return k;
    return 0;
}

}

MainLayout::MainLayout(MainApplication *app)
    : pu::ui::Layout(), app_(app), catalog_(app->GetConfig()),
      queue_(app->GetConfig(), app->GetInstaller(), app->GetDownloader()),
      updates_(app->GetConfig(), &catalog_, &library_, &queue_), web_(Shared())
{
    this->SetBackgroundColor(kBg);

    const Services sv = Shared();
    At(Tab::Discover)  = std::make_unique<DiscoverTab>(sv);
    At(Tab::Games)     = std::make_unique<BrowseTab>(sv, Source::Games);
    At(Tab::Ports)     = std::make_unique<BrowseTab>(sv, Source::Ports);
    At(Tab::Homebrew)  = std::make_unique<BrowseTab>(sv, Source::Homebrew);
    At(Tab::Search)    = std::make_unique<SearchTab>(sv);
    At(Tab::Library)   = std::make_unique<LibraryTab>(sv);
    At(Tab::Downloads) = std::make_unique<QueueTab>(sv);
    At(Tab::Settings)  = std::make_unique<SettingsTab>(sv);
    details_ = std::make_unique<DetailsTab>(sv);

    canvas_ = Canvas::New([this](Canvas &c) { Draw(c); });
    this->Add(canvas_);

    for(const Source s : kSources) catalog_.Reload(s);

    this->SetOnInput([this](const u64 kd, const u64, const u64 kh, const pu::ui::TouchPoint tp) {
        OnInput(kd, kh, tp);
    });
}

Services MainLayout::Shared() {
    return {app_->GetConfig(), &catalog_, &covers_, &queue_, &library_, &updates_, &updater_, this, &web_};
}

bool MainLayout::Side() const { return app_->GetConfig()->side_menu; }

// ---- Shell --------------------------------------------------------------------

void MainLayout::GoTo(Tab tab) {
    const bool details = in_details_;
    if(details) details_->Close();
    in_details_ = false;
    if(tab == tab_) {
        if(details) Enter(0, -22);
        return;
    }
    // From the side of the new tab.
    const float from = tab > tab_ ? 56 : -56;
    if(Side()) Enter(0, from);
    else Enter(from, 0);
    previous_ = tab_;
    tab_ = tab;
    At(tab)->OnEnter();
}

void MainLayout::OpenDetails(const EntryRef &entry) {
    details_->Open(entry);
    in_details_ = true;
    Enter(0, 0);
}

void MainLayout::CloseDetails() {
    details_->Close();
    in_details_ = false;
    Enter(0, -22);
}

void MainLayout::Enter(float dx, float dy) {
    page_start_ = motion::Now();
    page_dx_ = dx;
    page_dy_ = dy;
}

void MainLayout::Show(Notice notice) {
    toast_       = std::move(notice);
    toast_start_ = motion::Now();
}

void MainLayout::LanguageChanged() {
    pinx::i18n::Init(app_->GetConfig()->language);
    pinx::catalog::SetMetadataLanguage(pinx::catalog::LanguageOf(app_->GetConfig()->language));
    // Discover and Search keep translated row titles.
    const Services sv = Shared();
    At(Tab::Discover) = std::make_unique<DiscoverTab>(sv);
    At(Tab::Search)   = std::make_unique<SearchTab>(sv);
}

void MainLayout::OpenStores(Source tab) {
    GoTo(Tab::Settings);
    static_cast<SettingsTab &>(*At(Tab::Settings)).ShowStores(tab);
}

void MainLayout::StoresChanged() { static_cast<SettingsTab &>(*At(Tab::Settings)).StoresChanged(); }

// ---- Input --------------------------------------------------------------------

u64 MainLayout::Repeated(u64 kd, u64 kh) {
    if(const u64 down = kd & kArrows) {
        repeat_key_    = down;
        repeat_frames_ = 0;
    } else if(repeat_key_ && (kh & repeat_key_) == repeat_key_) {
        ++repeat_frames_;
        if(repeat_frames_ >= kRepeatDelay && (repeat_frames_ - kRepeatDelay) % kRepeatEvery == 0) return repeat_key_;
    } else {
        repeat_key_ = 0;
    }
    return 0;
}

void MainLayout::OnInput(u64 kd, u64 kh, pu::ui::TouchPoint tp) {
    // Not while the window still appears: leaving then would break the fade of Plutonium,
    // which never ends if another one runs inside it.
    if(closing_ || !app_->IsShown()) return;
    if(!restored_) {
        restored_ = true;
        library_.Reload();  // on any screen it is known what is installed
        if(const std::size_t n = queue_.Restore()) notices_.push_back({n == 1 ? tr("dl.restored_one") : trf("dl.restored", {std::to_string(n)})});
        const std::string update = pinx::app::Updater::TakeResult(app_->GetConfig()->auto_update);
        if(update == "ok") notices_.push_back({trf("update.done", {APP_VERSION})});
        else if(!update.empty()) notices_.push_back({tr(update == "failed" ? "update.not_replaced" : "update.elsewhere")});
        update_stays_ = !update.empty() && update != "ok";
        web_.Follow();  // after that: it clears what a version sent before had left
    }
    // The first frames are slow: a notice would be over before anyone saw it.
    if(frames_ <= kSettled && ++frames_ == kSettled) updater_.Check(app_->GetConfig()->beta_updates, true);
    if(!notices_.empty() && !dark_ && frames_ >= kSettled && motion::Now() - toast_start_ > ToastTime()) {
        Show(std::move(notices_.front()));
        notices_.erase(notices_.begin());
    }
#ifdef PNX_TEST_INPUT
    TestInput::Get().Next(kd, kh, tp);
#endif
    if(kd || kh || !tp.IsEmpty() || used_at_ == 0) used_at_ = motion::Now();
    if(Darkness(kd || kh || !tp.IsEmpty())) { kd = kh = 0; tp = {}; }
    kd = JoinSticks(kd);
    kh = JoinSticks(kh);
    kd |= Repeated(kd, kh);

    if(kd) OnButtons(kd);
    if(closing_) return;
    OnTouch(tp);
    if(closing_) return;

    catalog_.Tick();
    queue_.Tick();
    KeepAwake();
    library_.Tick();
    // An item that fails, or that may not open, says so on any screen.
    for(const auto &t : queue_.TakeNews()) {
        if(t->state == Transfer::State::Failed)
            notices_.push_back({trf("dl.toast_failed", {t->entry->name}), ProblemText(t->problem), kErr});
        else notices_.push_back({t->entry->name, Sentence(NoticesText(*t)), kWarn});
    }
    const auto installed = queue_.TakeInstalled();
    for(const auto &t : installed) library_.Remember(*t->entry, t->where);
    if(!installed.empty()) library_.Reload();
    updates_.Tick();
    WatchInstalled();
    // On any screen: the user may leave before it ends.
    if(LibraryStore::Outcome end; library_.TakeOutcome(end)) {
        if(R_SUCCEEDED(end.rc) || end.folder_left) {
            if(IsHomebrew(*end.title)) queue_.ForgetHomebrew(end.title->url);
            else queue_.Forget(end.title->title_id);
        }
        for(const auto id : end.shortcuts) queue_.Forget(id);
        if(R_SUCCEEDED(end.rc) || end.folder_left) {
            // The app is gone: what stayed of it goes under that.
            const bool stayed = end.shortcut_running || R_FAILED(end.shortcut_rc);
            std::string more = end.folder_left ? trf("library.folder_left", {ResultCode(end.rc)}) : "";
            if(stayed) more += (more.empty() ? "" : ". ") + (end.shortcut_running ? tr("library.shortcut_running") : trf("library.shortcut_left", {ResultCode(end.shortcut_rc)}));
            else if(more.empty() && !end.shortcuts.empty()) more = tr("library.shortcut_removed");
            Show({trf("library.removed", {end.title->name}), more, stayed || end.folder_left ? kWarn : kText2});
        }
        else Toast(end.rc == LibraryStore::kRefused ? tr("library.refused") : trf("library.remove_failed", {ResultCode(end.rc)}));
    }
    if(LibraryStore::Shortcut made; library_.TakeShortcut(made)) {
        const std::string &name = made.title->name;
        if(made.made == LibraryStore::Made::Failed) Show({trf("library.link_failed", {name}), made.error, kErr});
        else Toast(trf(made.made == LibraryStore::Made::New ? "library.linked" : "library.link_there", {name}));
    }
    queue_.SetHold(library_.Writing());
    WatchUpdate();
    // Before the screen, which then sees what the page changed and is not left with an old list.
    web_.Tick();
    const auto leave = web_.TakeRestart();
    if(leave == WebPanel::Leave::Found) {
        if(updater_.GetState() == pinx::app::Updater::State::Ready) { pinx::app::Updater::Accept(); Exit(); }
        else Toast(tr("update.failed_toast"));
    } else if(leave == WebPanel::Leave::Sent) {
        updater_.Stop();  // it writes in the same place
        if(pinx::app::Updater::AcceptUpload()) Exit();
        else Toast(tr("update.file"));
    }
    if(closing_) return;
    if(const EntryRef title = web_.TakeLaunch()) Launch(title);
    if(closing_) return;  // it started
    Current().Tick();
}

void MainLayout::SetDark(bool on) {
    dark_     = on;
    released_ = false;
    // Only the screen of the console has a light to turn off; a TV gets the black picture.
    appletSetLcdBacklightOffEnabled(on);
}

// Whether what is pressed is only about the screen: the press that turns it on does
// nothing else, and the one that turned it off does not turn it on.
bool MainLayout::Darkness(bool pressed) {
    if(!pressed) released_ = true;
    if(!dark_) return !released_;
    if((queue_.PendingCount() == 0 && !web_.Reachable()) || (pressed && released_)) SetDark(false);
    return true;
}

// The console may not sleep in the middle of it, nor while a browser may look for it. Whoever
// installs also asks for this, but takes it back in the end, even with another item still running.
void MainLayout::KeepAwake() {
    const bool work = !queue_.Active().empty(), web = web_.Reachable(), on = work || web;
    if(on ? awake_++ % 60 == 0 : awake_ > 0) appletSetMediaPlaybackState(on);
    if(!on) awake_ = 0;
    Hurry(work && dark_);
    // The HOME menu and the lock screen would stop the app, and the page with it.
    if(web != behind_) {
        behind_ = web;
        const auto type = appletGetAppletType();
        if(type == AppletType_Application || type == AppletType_SystemApplication)
            appletSetFocusHandlingMode(web ? AppletFocusHandlingMode_NoSuspend : AppletFocusHandlingMode_SuspendHomeSleep);
    }
    // Now that it does not sleep, the screen goes off instead.
    if(web && !dark_ && motion::Now() - used_at_ > DarkAfter() && appletGetFocusState() == AppletFocusState_InFocus) SetDark(true);
}

// What the system does while a game loads: the processor goes faster and the GPU, to its
// minimum. Only with the screen off, when there is nothing to draw.
void MainLayout::Hurry(bool on) {
    if(on == fast_) return;
    fast_ = on;
    appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
}

// Discover, where the app opens, already shows it. Who has gone elsewhere is told once.
void MainLayout::WatchInstalled() {
    const std::size_t n = updates_.All().size(), running = updates_.Running();
    if(n > 0 && !told_updates_ && frames_ >= kSettled && !catalog_.Busy()) {
        told_updates_ = true;
        if((tab_ != Tab::Discover || in_details_) && updates_.Left() > 0) notices_.push_back({n == 1 ? tr("updates.found_one") : trf("updates.found", {std::to_string(n)}), tr("updates.where")});
    }
    if(updating_ && n == 0 && catalog_.Busy()) return;  // a store that is being read again has none
    if(updating_ && n == 0) notices_.push_back({tr("updates.done")});
    updating_ = n > 0 && (updating_ || running > 0);
}

// The download goes on while the user is on another screen.
void MainLayout::WatchUpdate() {
    using Updater = pinx::app::Updater;
    using State   = Updater::State;
    // The user changed which versions count: what was found by the other choice, even
    // if already downloaded, is not used, and the search starts again.
    if(const bool beta = app_->GetConfig()->beta_updates; frames_ >= kSettled && (update_again_ || beta != updater_.Beta())) {
        Updater::SetPending(false, {});
        update_refused_ = false;
        update_seen_    = State::Idle;
        const State now = updater_.GetState();
        update_again_ = now == State::Checking || now == State::Downloading;  // even if the choice goes back meanwhile
        if(update_again_) updater_.Cancel();
        else updater_.Check(beta);
        return;
    }
    // The rest, with the notes of the release, only when there is something to see.
    if(const State now = updater_.GetState(); now == update_seen_ && now != State::Available && now != State::Ready) return;
    const auto u = updater_.Get();
    const State before = std::exchange(update_seen_, u.state);
    update_version_ = u.version;
    const bool automatic = app_->GetConfig()->auto_update && Updater::CanReplace() && !update_stays_;

    // The setting may change at any time, also with a version already found.
    if(!automatic) update_refused_ = false;
    else if(before == State::Downloading && u.state == State::Available) update_refused_ = true;
    if(u.state == State::Available && automatic && !update_refused_) { updater_.Download(); return; }
    if(u.state == State::Ready) Updater::SetPending(automatic, u);

    if(before == u.state || tab_ == Tab::Settings) return;
    if(u.state == State::Available && before == State::Checking) notices_.push_back({trf("update.found_title", {u.version}), trf("update.found_text", {glyph::StickR}), kText2, true});
    else if(u.state == State::Ready) notices_.push_back({trf("update.ready_title", {u.version}), trf(automatic ? "update.pending_text" : "update.ready_text", {glyph::StickR}), kText2, true});
    else if(u.state == State::Failed) notices_.push_back({tr("update.failed_toast")});
}

// The button under the logo, its notice and the right stick.
void MainLayout::OpenUpdate() {
    menu_open_ = false;
    if(toast_.update) toast_start_ = -100;
    std::erase_if(notices_, [](const Notice &n) { return n.update; });
    GoTo(Tab::Settings);
    static_cast<SettingsTab &>(*At(Tab::Settings)).OpenUpdate();
}

void MainLayout::OnButtons(u64 k) {
    if(k & key::A) canvas_->Press();
    if(exit_open_) {
        if(k & (key::Left | key::Right)) exit_yes_ = (k & key::Left) != 0;
        else if(k & (key::B | HidNpadButton_Plus)) exit_open_ = false;
        else if(k & key::A) { exit_open_ = false; if(exit_yes_) ExitOrLaunch(); }
        return;
    }
    if(k & HidNpadButton_Plus) { menu_open_ = false; AskExit(); return; }
    if((k & HidNpadButton_StickR) && UpdateWaits() && !Current().HasOverlay()) { OpenUpdate(); return; }
    if(menu_open_) { OnMenu(k); return; }
    if((k & HidNpadButton_StickL) && Side() && !Current().HasOverlay()) { ToggleMenu(); return; }

    if(!Current().HasOverlay()) {
        if(k & HidNpadButton_Minus) { GoTo(Tab::Downloads); return; }
        if(k & (HidNpadButton_L | HidNpadButton_R)) {
            const s32 d = (k & HidNpadButton_R) ? 1 : kTabCount - 1;
            GoTo(static_cast<Tab>((static_cast<s32>(tab_) + d) % kTabCount));
            return;
        }
    }
    Current().OnButton(k);
}

void MainLayout::ToggleMenu() {
    menu_open_ = !menu_open_;
    menu_at_   = static_cast<s32>(tab_);
}

// While it is open the screen gets no buttons.
void MainLayout::OnMenu(u64 k) {
    if(menu_at_ == kOnUpdate && !UpdateWaits()) menu_at_ = 0;
    if(k & (key::B | HidNpadButton_StickL)) menu_open_ = false;
    else if((k & key::A) && menu_at_ == kOnUpdate) OpenUpdate();
    else if(k & key::A) { menu_open_ = false; GoTo(static_cast<Tab>(menu_at_)); }
    else if(k & HidNpadButton_Minus) { menu_open_ = false; GoTo(Tab::Downloads); }
    else if(k & (HidNpadButton_L | HidNpadButton_R)) {
        menu_at_ = (static_cast<s32>(tab_) + ((k & HidNpadButton_R) ? 1 : kTabCount - 1)) % kTabCount;
        GoTo(static_cast<Tab>(menu_at_));
    }
    else if((k & key::Up) && menu_at_ > (UpdateWaits() ? kOnUpdate : 0)) --menu_at_;
    else if((k & key::Down) && menu_at_ < kTabCount - 1) ++menu_at_;
}

void MainLayout::OnTouch(const pu::ui::TouchPoint &tp) {
    if(!tp.IsEmpty()) {
        if(!touching_) {
            touching_ = true;
            dragged_  = false;
            touch_x0_ = tp.x;
            touch_y0_ = tp.y;
            step_x_ = step_y_ = 0;
        }
        touch_x_ = tp.x;
        touch_y_ = tp.y;
        const s32 dx = touch_x0_ - tp.x, dy = touch_y0_ - tp.y;
        if(std::abs(dx) >= kTapSlack || std::abs(dy) >= kTapSlack) dragged_ = true;
        if(!dragged_ || exit_open_ || menu_open_) return;
        const s32 sx = dx / kDragStep, sy = dy / kDragStep;
        if(sx != step_x_) { Current().OnDrag(sx - step_x_, 0); step_x_ = sx; }
        if(sy != step_y_) { Current().OnDrag(0, sy - step_y_); step_y_ = sy; }
        return;
    }
    if(!touching_) return;
    touching_ = false;
    if(!dragged_) OnTap(touch_x_, touch_y_);
}

void MainLayout::OnTap(s32 x, s32 y) {
    if(exit_open_) {
        if(kExitYes.Has(x, y)) { exit_open_ = false; ExitOrLaunch(); }
        else if(kExitNo.Has(x, y) || !kDialog.Has(x, y)) exit_open_ = false;
        return;
    }
    if(Current().HasOverlay()) { Current().OnTap(x, y); return; }
    if(UpdateWaits()) {
        const bool told = toast_.update && motion::Now() - toast_start_ < ToastTime();
        // The button is low: around it counts too, but not below, where the page begins.
        const Box &b = update_box_, wide{b.x - 8, b.y - 4, b.w + 16, b.h + 4};
        if(wide.Has(x, y) || (told && toast_box_.Has(x, y))) { OpenUpdate(); return; }
    }
    for(s32 i = 0; i < kTabCount; ++i) {
        Box b = tab_box_[i];
        // The whole height of the header, and half of the way to the next one.
        if(!Side()) { const s32 gap = i < kLabeled ? 4 : 8; b = {b.x - gap, 0, b.w + 2 * gap, 96}; }
        if(b.Has(x, y)) { menu_open_ = false; GoTo(static_cast<Tab>(i)); return; }
    }
    if(Side()) {
        const s32 w = menu_open_ ? kMenuW : kRailW;
        if(y < kMenuTop && x < w + kArrow / 2 + 8) { ToggleMenu(); return; }
        if(x < w) return;
    }
    for(const auto &[box, k] : footer_) if(box.Has(x, y)) { OnButtons(k); return; }
    if(menu_open_) { menu_open_ = false; return; }
    Current().OnTap(x - current_page.dx, y - current_page.dy);
}

// ---- Exit ---------------------------------------------------------------------

void MainLayout::AskExit() {
    launch_.reset();
    update_ = false;
    if(queue_.PendingCount() == 0) { Exit(); return; }
    exit_open_ = true;
    exit_yes_  = false;
    exit_start_ = motion::Now();
}

void MainLayout::Launch(const EntryRef &title) {
    if(queue_.PendingCount() == 0) { StartGame(title); return; }
    AskExit();
    launch_ = title;
}

void MainLayout::ApplyUpdate() {
    if(queue_.PendingCount() == 0) {
        pinx::app::Updater::Accept();
        Exit();
        return;
    }
    AskExit();
    update_ = true;
}

void MainLayout::ExitOrLaunch() {
    if(update_) pinx::app::Updater::Accept();
    if(launch_) StartGame(launch_);
    else Exit();
}

void MainLayout::StartGame(const EntryRef &title) {
    // Asked before closing anything, so that a refusal leaves the app as it was.
    const Result rc = LibraryStore::Launch(*title);
    if(R_FAILED(rc)) {
        Toast(trf("library.play_failed", {ResultCode(rc)}));
        return;
    }
    Exit();
}

void MainLayout::Exit() {
    closing_ = true;
    if(awake_ > 0) appletSetMediaPlaybackState(false);
    Hurry(false);
    queue_.Keep();
    queue_.CancelAll();
    // The threads use the network, which main() closes right after the window.
    web_.Stop();
    catalog_.Stop();
    details_->StopMetadata();
    covers_.Stop();
    library_.Stop();
    updater_.Stop();
    queue_.Stop();
    app_->FadeOut();
    canvas_->Release();
    covers_.Release();
    app_->Leave();
}

// ---- Drawing ------------------------------------------------------------------

void MainLayout::Draw(Canvas &c) {
    using namespace motion;
    if(dark_) {
        c.Rect(0, 0, kScreenW, kScreenH, {0, 0, 0, 255});
        covers_.EndFrame();
#ifdef PNX_TEST_INPUT
        TestInput::Get().AfterDraw();
#endif
        return;
    }
    Screen &screen = Current();
    const bool side = Side();
    current_page = side ? kBesideMenu : kUnderTitles;
    const float open = side ? c.Hot(0x3E40, menu_open_) : 0;
    DrawAmbient(c);
    c.Capture();
    {
        const float t = EaseOut(Progress(page_start_, 0.42));
        const s32 left = side ? kRailW : 0, top = 96 + current_page.dy;
        c.Clip(left, top, kScreenW - left, kFooterY - top);
        const Canvas::Layer page(c, t, static_cast<float>(current_page.dx) + (1 - t) * page_dx_, static_cast<float>(current_page.dy) + (1 - t) * page_dy_);
        screen.Draw(c);
        c.Unclip();
    }
    if(open > 0) c.Veil(open);
    DrawFooter(c);
    if(side) DrawMenu(c, open);
    else DrawHeader(c);

    if(screen.HasOverlay()) {
        if(!overlay_shown_) overlay_start_ = Now();
        c.SetEnter(EaseOut(Progress(overlay_start_, 0.32)));
        c.Veil(c.Enter());
        screen.DrawOverlay(c);
    }
    overlay_shown_ = screen.HasOverlay();
    if(exit_open_) DrawExit(c);
    DrawToast(c);
    covers_.SetLight(queue_.PendingCount() > 0);
    covers_.EndFrame();
#ifdef PNX_TEST_INPUT
    TestInput::Get().AfterDraw();
#endif
}

void MainLayout::DrawAmbient(Canvas &c) {
    using namespace motion;
    const Screen &screen = Current();
    if(const EntryRef e = screen.Ambient(); e && !e->icon_url.empty()) {
        if(e->icon_url != next_light_) { next_light_ = e->icon_url; next_light_start_ = Now(); }
        // Only after the focus rests, and once it can be shown.
        if(next_light_ != light_ && Now() - next_light_start_ > 0.18 && Now() - light_start_ > 0.5 && BlurOf(covers_, next_light_)) {
            old_light_   = light_;
            light_       = next_light_;
            light_start_ = Now();
        }
    }
    const float t = EaseInOut(Progress(light_start_, 0.7));
    light_level_ += (screen.AmbientLevel() - light_level_) * 0.08f;
    if(t < 1 && !old_light_.empty()) c.Ambient(covers_.Get(old_light_, CoverStore::Size::Blur), light_level_);
    if(!light_.empty()) c.Ambient(covers_.Get(light_, CoverStore::Size::Blur), light_level_ * t);
}

void MainLayout::DrawToast(Canvas &c) {
    using namespace motion;
    const double age = Now() - toast_start_;
    const double time = ToastTime();
    if(age > time) return;
    const float in = EaseOut(Progress(toast_start_, 0.45)), out = Progress(toast_start_, 0.25, time - 0.25);
    c.Capture();
    const s32 dx = current_page.dx + Right() - 1872;  // against the right side of the page
    const Canvas::Layer slide(c, in * (1 - out), static_cast<float>(dx) + (1 - in) * 60 + out * out * 36, static_cast<float>(current_page.dy));
    if(toast_.update) {
        const Box b{1112, 108, 760, 148};
        toast_box_ = {b.x + dx, b.y + current_page.dy, b.w, b.h};
        c.Shadow(b.x, b.y, b.w, b.h, 20, 32, 0.6f);
        c.Glass(b.x, b.y, b.w, b.h, 20, 0.8f);
        DrawLogo(c, b.x + 24, b.y + 30, 84);
        c.TextFit(b.x + 128, b.y + 24, b.w - 152, toast_.text, kHead, kText);
        c.TextFit(b.x + 128, b.y + 80, b.w - 152, toast_.detail, kSmall, toast_.color);
        c.RoundRect(b.x + 20, b.y + b.h - 6, static_cast<s32>((b.w - 40) * (1 - age / time)), 2, 1, kText2);
        return;
    }
    // Two reasons may need a second line.
    const s32 lines = toast_.detail.empty() ? 0 : static_cast<s32>(c.Wrap(toast_.detail, kSmall, 604, 2).lines.size());
    const s32 h = 72 + lines * 40;
    c.Shadow(1212, 108, 660, h, 16, 24, 0.5f);
    c.Glass(1212, 108, 660, h, 16, 0.6f);
    c.TextFit(1240, 124, 604, toast_.text, kSmall, kText);
    if(lines > 0) c.TextWrap(1240, 164, 604, 2, toast_.detail, kSmall, toast_.color);
    c.RoundRect(1228, 102 + h, static_cast<s32>(628 * (1 - age / time)), 2, 1, kText2);
}

Canvas::Color MainLayout::TabColor(Canvas &c, s32 i) {
    const float hot = c.Hot(0x7AB0 + static_cast<std::uint64_t>(i), i == static_cast<s32>(tab_));
    auto color = kText2;
    color.r = color.g = static_cast<u8>(motion::Lerp(kText2.r, kText.r, hot));
    color.b = static_cast<u8>(motion::Lerp(kText2.b, kText.b, hot));
    return color;
}

// A new version waits for the user: until it is in place.
bool MainLayout::UpdateWaits() const {
    using State = pinx::app::Updater::State;
    return update_seen_ == State::Available || update_seen_ == State::Ready || (update_seen_ == State::Failed && !update_version_.empty());
}

// The mug, the only icon with its own colors: almost empty until the new version fills it.
void MainLayout::DrawLogo(Canvas &c, s32 x, s32 y, s32 size) {
    const bool empty = UpdateWaits() || update_seen_ == pinx::app::Updater::State::Downloading;
    c.DrawIcon(empty ? Icon::EmptyLogo : Icon::Logo, x, y, size, {255, 255, 255, 255});
}

// Light, going slowly down to gray and back. Only the arrow, or also |label| as |shown| goes to 1.
void MainLayout::DrawUpdateButton(Canvas &c, const Box &b, const std::string &label, float shown) {
    update_box_ = b;
    const float light = 0.5f + 0.5f * static_cast<float>(std::cos(motion::Now() * 2.6));
    auto fill = kText;
    fill.r = fill.g = static_cast<u8>(motion::Lerp(kText2.r, kText.r, light));
    fill.b = static_cast<u8>(motion::Lerp(kText2.b, kText.b, light));
    for(const s32 out : {6, 3}) c.RoundRect(b.x - out, b.y - out, b.w + 2 * out, b.h + 2 * out, b.h / 2 + out, {255, 255, 255, static_cast<u8>(36 * light)});
    c.RoundRect(b.x, b.y, b.w, b.h, b.h / 2, fill);
    constexpr s32 kArrowW = 26, kGap = 8;
    const std::string &text = c.Fit(label, kSmall, b.w - kArrowW - kGap - 32);
    const s32 all = kArrowW + kGap + c.Width(text, kSmall), alone = b.x + (b.w - kArrowW) / 2, beside = b.x + (b.w - all) / 2;
    c.DrawIcon(Icon::Downloads, static_cast<s32>(motion::Lerp(alone, beside, shown)), b.y + (b.h - kArrowW) / 2, kArrowW, kOnLight);
    if(shown <= 0) return;
    const Canvas::Layer name(c, shown);
    c.Text(beside + kArrowW + kGap, b.y + (b.h - Canvas::LineHeight(kSmall)) / 2, text, kSmall, kOnLight);
}

// How many downloads are not over yet.
void MainLayout::DrawPending(Canvas &c, s32 x, s32 y) {
    const std::size_t n = queue_.PendingCount();
    if(n == 0) return;
    c.RoundRect(x, y, 44, 40, 20, kText);
    c.TextCenter(x, y, 44, 40, n > 9 ? "9+" : std::to_string(n), kSmall, kOnLight);
}

// 48x22, with the tip.
void MainLayout::DrawBattery(Canvas &c, s32 x, s32 y) {
    const BatteryInfo &b = Battery();
    c.RoundRect(x, y, 44, 22, 7, {255, 255, 255, 70});
    c.RoundRect(x + 45, y + 7, 3, 8, 1, {255, 255, 255, 110});
    c.RoundRect(x + 3, y + 3, std::max(4, 38 * b.percent / 100), 16, 4, b.charging ? kOk : b.percent <= kLowBattery ? kErr : kText);
    if(b.charging) c.DrawIcon(Icon::Bolt, x + 11, y, 22, kText);
}

// |open| goes from the rail (0) to the whole menu (1).
void MainLayout::DrawMenu(Canvas &c, float open) {
    const s32 w = static_cast<s32>(motion::Lerp(kRailW, kMenuW, open));
    c.Shadow(0, 0, w, kScreenH, 0, 60, 0.6f * open);
    c.Glass(-40, -40, w + 40, kScreenH + 80, 28);
    c.Clip(0, 0, w, kScreenH);
    DrawLogo(c, 16, 24, 48);
    if(open > 0) {
        const Canvas::Layer names(c, open);
        c.Text(80, 23, "NewBrew", kHead, kText);
    }

    c.Glass(8, static_cast<s32>(pill_y_.To(static_cast<float>(MenuY(static_cast<s32>(tab_))), 16)), w - 16, 64, 20, 0.7f);
    for(s32 i = 0; i < kTabCount; ++i) {
        const s32 y = MenuY(i);
        tab_box_[i] = {0, y, w, 64};
        const auto color = TabColor(c, i);
        c.DrawIcon(kIcons[i], 24, y + 16, 32, color);
        if(open > 0) {
            const Canvas::Layer names(c, open);
            c.TextFit(80, y + 11, kMenuW - 80 - 32, tr(kLabels[i]), kBody, color);
        }
        if(menu_open_ && i == menu_at_) c.Focus(12, y + 4, w - 24, 56, 16);
    }
    if(UpdateWaits()) {
        const Box b{static_cast<s32>(motion::Lerp(10, 16, open)), 77, w - static_cast<s32>(motion::Lerp(20, 32, open)), 36};
        DrawUpdateButton(c, b, trf("details.update_to", {update_version_}), open);
        if(menu_open_ && menu_at_ == kOnUpdate) c.Focus(b.x, b.y, b.w, b.h, b.h / 2);
    }
    for(const auto &[tab, waits] : {std::pair{Tab::Settings, UpdateWaits()}, {Tab::Library, updates_.Left() > 0}})
        if(waits) c.RoundRect(static_cast<s32>(motion::Lerp(52, kMenuW - 54, open)), MenuY(static_cast<s32>(tab)) + static_cast<s32>(motion::Lerp(8, 25, open)), 14, 14, 7, kText);
    if(Battery().ok) {
        const std::string percent = std::to_string(Battery().percent) + "%";
        DrawBattery(c, 16, static_cast<s32>(motion::Lerp(758, 791, open)));
        if(open < 1) { const Canvas::Layer under(c, 1 - open); c.Text((kRailW - c.Width(percent, kBadge)) / 2, 786, percent, kBadge, kText2); }
        if(open > 0) { const Canvas::Layer beside(c, open); c.Text(80, 783, percent, kSmall, kText2); }
    }
    const s32 y = MenuY(static_cast<s32>(Tab::Downloads));
    DrawPending(c, static_cast<s32>(motion::Lerp(34, kMenuW - 76, open)), y + static_cast<s32>(motion::Lerp(-10, 12, open)));
    if(const auto active = queue_.Active(); !active.empty() && active.front()->Overall() > 0)
        c.Bar(20, y + 56, w - 40, 4, active.front()->Overall());
    c.Unclip();
    // On the edge, so that the logo stays in the column of the icons.
    const s32 at = w - kArrow / 2, top = 48 - kArrow / 2;
    c.RoundRect(at, top, kArrow, kArrow, kArrow / 2, kRaised);
    c.Glass(at, top, kArrow, kArrow, kArrow / 2, 1);
    c.DrawIcon(menu_open_ ? Icon::Collapse : Icon::Expand, at + 7, top + 7, kArrow - 14, kText);
}

void MainLayout::DrawHeader(Canvas &c) {
    DrawLogo(c, kMargin - 4, 22, 52);
    if(UpdateWaits()) {
        const std::string label = tr("update.exit_yes");
        DrawUpdateButton(c, {kMargin, 75, c.Width(label, kSmall) + 70, 36}, label, 1);
    }
    s32 x = 104 + c.Text(104, 23, "NewBrew", kHead, kText) + 24;
    for(s32 i = 0; i < kLabeled; ++i) {
        tab_box_[i] = {x, 18, 68 + c.Width(tr(kLabels[i]), kBody) + 24, 60};
        x += tab_box_[i].w + 8;
    }
    // The battery in the corner, over its number: beside it, the tabs would have no room.
    const s32 end = Battery().ok ? 1872 - 84 : 1872;
    if(Battery().ok) {
        DrawBattery(c, 1810, 23);
        const std::string percent = std::to_string(Battery().percent) + "%";
        c.Text(1834 - c.Width(percent, kSmall) / 2, 47, percent, kSmall, kText2);
    }
    // The icons are 80 apart, and make room for the counter only while there is one.
    const bool counts = queue_.PendingCount() > 0;
    const s32 room = static_cast<s32>(counter_.To(counts ? 40 : 0, 16));
    tab_box_[static_cast<s32>(Tab::Search)]    = {end - 224 - room, 18, 64, 60};
    tab_box_[static_cast<s32>(Tab::Downloads)] = {end - 144 - room, 18, counts ? 112 : 64, 60};
    tab_box_[static_cast<s32>(Tab::Settings)]  = {end - 64, 18, 64, 60};
    // One pill that slides to the current tab.
    const Box &now = tab_box_[static_cast<s32>(tab_)];
    c.Glass(static_cast<s32>(pill_x_.To(static_cast<float>(now.x), 16)), now.y, static_cast<s32>(pill_w_.To(static_cast<float>(now.w), 16)), now.h, now.h / 2, 0.7f);
    for(s32 i = 0; i < kTabCount; ++i) {
        const Box &b = tab_box_[i];
        const auto color = TabColor(c, i);
        c.DrawIcon(kIcons[i], b.x + (i < kLabeled ? 24 : 16), 32, 32, color);
        if(i < kLabeled) c.Text(b.x + 68, 27, tr(kLabels[i]), kBody, color);
    }

    if(UpdateWaits())
        c.RoundRect(tab_box_[static_cast<s32>(Tab::Settings)].x + 44, 26, 14, 14, 7, kText);
    if(updates_.Left() > 0) c.RoundRect(tab_box_[static_cast<s32>(Tab::Library)].x + 48, 26, 14, 14, 7, kText);

    if(!counts) return;
    const s32 at = tab_box_[static_cast<s32>(Tab::Downloads)].x;
    DrawPending(c, at + 58, 28);
    const auto active = queue_.Active();
    if(!active.empty() && active.front()->Overall() > 0) c.Bar(at + 16, 72, 80, 4, active.front()->Overall());
}

void MainLayout::DrawFooter(Canvas &c) {
    Hints hints;
    if(menu_open_) hints = {{glyph::A, tr("hints.open")}, {glyph::B, tr("hints.minimize")}};
    else hints = Current().GetHints();
    if(Side() && !menu_open_) hints.push_back({glyph::StickL, tr("hints.menu")});
    // The button of the frame says the same: without room, what happened to a store comes first.
    if(UpdateWaits() && (hints.size() < 6 || catalog_.Troubles().empty())) hints.push_back({glyph::StickR, tr("update.exit_yes")});
    hints.push_back({std::string(glyph::L) + " " + glyph::R, tr("hints.tabs")});
    hints.push_back({glyph::Plus, tr("hints.exit")});
    footer_.clear();
    s32 right = current_page.dx + Right();
    for(auto it = hints.rbegin(); it != hints.rend(); ++it) {
        const auto &[buttons, label] = *it;
        // What can be done here stands out from the two that are always there.
        const s32 w = c.TextRight(right, 1030, buttons + "  " + label, kSmall, it - hints.rbegin() < 2 ? kText2 : kText), x = right - w;
        // Half of the gap on each side. Of a pair, the first glyph is the first button
        // and all the rest is the second.
        const Box all{x - 18, kFooterY, w + 36, kScreenH - kFooterY};
        const auto space = buttons.find(' ');
        if(space == std::string::npos) {
            footer_.push_back({all, KeyOf(buttons)});
        } else {
            const s32 first = 18 + c.Width(buttons.substr(0, space + 1), kSmall);
            footer_.push_back({{all.x, all.y, first, all.h}, KeyOf(buttons.substr(0, space))});
            footer_.push_back({{all.x + first, all.y, all.w - first, all.h}, KeyOf(buttons.substr(space + 1))});
        }
        right = x - 36;
    }
    if(!menu_open_) DrawStatus(c, current_page.dx + kMargin, right - 12);
}

// The stores open with what they sent the last time and are brought up to date while the
// app is used: this tells it, and stays when one could not be.
void MainLayout::DrawStatus(Canvas &c, s32 x, s32 right) {
    using namespace motion;
    if(right - x < 160) return;
    const bool busy = catalog_.Busy();
    if(busy != was_busy_) {
        (busy ? busy_since_ : rested_at_) = Now();
        if(busy) { status_bar_ = {}; refreshed_ = 0; }
        was_busy_ = busy;
    }
    if(busy) {
        const auto a = catalog_.Now();
        refreshed_ = std::max(refreshed_, a.stores);
        const Canvas::Layer in(c, Progress(busy_since_, 0.3, 0.2));
        c.Bar(x, 1044, 160, 8, std::max(0.04, static_cast<double>(status_bar_.To(static_cast<float>(a.ratio * 160), 8)) / 160), true);
        if(right - x > 300) c.TextFit(x + 180, 1030, right - x - 180, BusyText(catalog_), kSmall, kText2);
        return;
    }

    if(catalog_.Troubles().empty()) {
        const double age = Now() - rested_at_;
        if(age > kUpdatedTime || refreshed_ == 0) return;
        const Canvas::Layer out(c, 1 - Progress(rested_at_, 0.4, kUpdatedTime - 0.4));
        c.DrawIcon(Icon::Check, x, 1034, 28, kOk);
        c.TextFit(x + 40, 1030, right - x - 40, tr(refreshed_ == 1 ? "status.updated_one" : "status.updated"), kSmall, kText2);
        return;
    }
    const Said said = TroubleText(catalog_);
    c.TextFit(x, 1030, right - x, said.text, kSmall, ToneColor(said.tone));
}

void MainLayout::DrawExit(Canvas &c) {
    const float t = motion::EaseOut(motion::Progress(exit_start_, 0.32));
    c.Veil(t);
    const Canvas::Layer pop(c, t, 0, 0, 0.94f + 0.06f * t, 960, 540);
    c.Shadow(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 22, 48, 0.6f);
    c.Glass(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 22, 0.25f);
    c.TextFit(608, 412, 704, launch_ ? trf("library.play_title", {launch_->name}) : tr(update_ ? "update.exit_title" : "exit.title"), kTitle, kText);
    c.TextWrap(608, 484, 704, 2, tr("exit.text"), kBody, kText);
    DrawButton(c, kExitYes, tr(launch_ ? "library.play" : update_ ? "update.exit_yes" : "exit.yes"), ButtonStyle::Secondary, exit_yes_);
    DrawButton(c, kExitNo, tr(launch_ || update_ ? "hints.cancel" : "exit.no"), ButtonStyle::Primary, !exit_yes_);
}

}
