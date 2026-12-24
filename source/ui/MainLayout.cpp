#include <ui/MainLayout.hpp>

#include <algorithm>
#include <cstdlib>

#include <app/I18n.hpp>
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
constexpr double kToastTime = 3;
constexpr s32 kRepeatDelay = 24, kRepeatEvery = 6;
constexpr u64 kArrows = key::Up | key::Down | key::Left | key::Right;

// Both sticks count as the D-pad.
u64 JoinSticks(u64 k) {
    if(k & (HidNpadButton_StickLUp    | HidNpadButton_StickRUp))    k |= key::Up;
    if(k & (HidNpadButton_StickLDown  | HidNpadButton_StickRDown))  k |= key::Down;
    if(k & (HidNpadButton_StickLLeft  | HidNpadButton_StickRLeft))  k |= key::Left;
    if(k & (HidNpadButton_StickLRight | HidNpadButton_StickRRight)) k |= key::Right;
    return k;
}

}

MainLayout::MainLayout(MainApplication *app)
    : pu::ui::Layout(), app_(app), catalog_(app->GetConfig()),
      queue_(app->GetConfig(), app->GetInstaller(), app->GetDownloader())
{
    this->SetBackgroundColor(kBg);

    const Services sv = Shared();
    tabs_[0] = std::make_unique<DiscoverTab>(sv);
    tabs_[1] = std::make_unique<BrowseTab>(sv, Source::Games);
    tabs_[2] = std::make_unique<BrowseTab>(sv, Source::Ports);
    tabs_[3] = std::make_unique<SearchTab>(sv);
    tabs_[4] = std::make_unique<LibraryTab>(sv);
    tabs_[5] = std::make_unique<QueueTab>(sv);
    tabs_[6] = std::make_unique<SettingsTab>(sv);
    details_ = std::make_unique<DetailsTab>(sv);

    canvas_ = Canvas::New([this](Canvas &c) { Draw(c); });
    this->Add(canvas_);

    catalog_.Reload(Source::Games);
    catalog_.Reload(Source::Ports);

    this->SetOnInput([this](const u64 kd, const u64, const u64 kh, const pu::ui::TouchPoint tp) {
        OnInput(kd, kh, tp);
    });
}

Services MainLayout::Shared() {
    return {app_->GetConfig(), &catalog_, &covers_, &queue_, &library_, &updater_, this};
}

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
    Enter(tab > tab_ ? 56 : -56, 0);
    previous_ = tab_;
    tab_ = tab;
    tabs_[static_cast<s32>(tab)]->OnEnter();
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

void MainLayout::Toast(const std::string &text) {
    toast_        = text;
    toast_start_  = motion::Now();
}

void MainLayout::LanguageChanged() {
    pinx::i18n::Init(app_->GetConfig()->language);
    // Discover and Search keep translated row titles.
    const Services sv = Shared();
    tabs_[0] = std::make_unique<DiscoverTab>(sv);
    tabs_[3] = std::make_unique<SearchTab>(sv);
}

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
    if(closing_) return;
    if(!restored_) {
        restored_ = true;
        if(const std::size_t n = queue_.Restore()) notice_ = (n == 1 ? tr("dl.restored_one") : trf("dl.restored", {std::to_string(n)}));
        const std::string update = pinx::app::Updater::TakeResult();
        if(update == "ok") notice_ = trf("update.done", {APP_VERSION});
        else if(!update.empty()) notice_ = tr(update == "failed" ? "update.not_replaced" : "update.elsewhere");
        if(!app_->GetConfig()->notice_seen) {
            about_stores_.Ask(tr("notice.title"), tr("notice.text"), {tr("notice.ok")}, {});
            overlay_start_ = motion::Now();
        }
    }
    // The first frames are slow: a notice would be over before anyone saw it.
    if(!notice_.empty() && !about_stores_.Open() && ++frames_ > 30) { Toast(notice_); notice_.clear(); }
#ifdef PNX_TEST_INPUT
    TestInput::Get().Next(kd, kh, tp);
#endif
    kd = JoinSticks(kd);
    kh = JoinSticks(kh);
    kd |= Repeated(kd, kh);

    if(kd) OnButtons(kd);
    if(closing_) return;
    OnTouch(tp);
    if(closing_) return;

    catalog_.Tick();
    queue_.Tick();
    library_.Tick();
    // On any screen: the user may leave before it ends.
    if(LibraryStore::Outcome end; library_.TakeOutcome(end)) {
        if(R_SUCCEEDED(end.rc)) queue_.Forget(end.title->title_id);
        Toast(R_SUCCEEDED(end.rc) ? trf("library.removed", {end.title->name})
                                  : trf("library.remove_failed", {std::to_string(2000 + R_MODULE(end.rc)) + "-" + std::to_string(R_DESCRIPTION(end.rc))}));
    }
    queue_.SetHold(library_.Removing() != nullptr);
    WatchUpdate();
    Current().Tick();
}

// The download goes on while the user is on another screen.
void MainLayout::WatchUpdate() {
    using State = pinx::app::Updater::State;
    const State now = updater_.Get().state;
    if(now == update_seen_) return;
    if(update_seen_ == State::Downloading && tab_ != Tab::Settings) {
        if(now == State::Ready) Toast(tr("update.ready_toast"));
        else if(now == State::Failed) Toast(tr("update.failed_toast"));
    }
    update_seen_ = now;
}

void MainLayout::OnButtons(u64 k) {
    if(k & key::A) canvas_->Press();
    if(about_stores_.Open()) { about_stores_.OnButton(k); NoticeRead(); return; }
    if(exit_open_) {
        if(k & (key::Left | key::Right)) exit_yes_ = (k & key::Left) != 0;
        else if(k & (key::B | HidNpadButton_Plus)) exit_open_ = false;
        else if(k & key::A) { exit_open_ = false; if(exit_yes_) ExitOrLaunch(); }
        return;
    }
    if(k & HidNpadButton_Plus) { AskExit(); return; }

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
        if(!dragged_ || exit_open_ || about_stores_.Open()) return;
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
    if(about_stores_.Open()) { about_stores_.OnTap(x, y); NoticeRead(); return; }
    if(exit_open_) {
        if(kExitYes.Has(x, y)) { exit_open_ = false; ExitOrLaunch(); }
        else if(kExitNo.Has(x, y) || !kDialog.Has(x, y)) exit_open_ = false;
        return;
    }
    if(!Current().HasOverlay()) {
        for(s32 i = 0; i < kTabCount; ++i) if(tab_box_[i].Has(x, y)) { GoTo(static_cast<Tab>(i)); return; }
    }
    Current().OnTap(x, y);
}

void MainLayout::NoticeRead() {
    if(about_stores_.Open()) return;
    app_->GetConfig()->notice_seen = true;
    if(!app_->GetConfig()->Save()) Toast(tr("settings.save_failed"));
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
        Toast(trf("library.play_failed", {std::to_string(2000 + R_MODULE(rc)) + "-" + std::to_string(R_DESCRIPTION(rc))}));
        return;
    }
    Exit();
}

void MainLayout::Exit() {
    closing_ = true;
    queue_.Keep();
    queue_.CancelAll();
    // The threads use the network, which main() closes right after the window.
    catalog_.Stop();
    details_->StopMetadata();
    covers_.Stop();
    library_.Stop();
    updater_.Stop();
    queue_.Stop();
    app_->FadeOut();
    canvas_->Release();
    covers_.Release();
    app_->Close();
}

// ---- Drawing ------------------------------------------------------------------

void MainLayout::Draw(Canvas &c) {
    using namespace motion;
    Screen &screen = Current();
    DrawAmbient(c);
    c.Capture();
    {
        const float t = EaseOut(Progress(page_start_, 0.42));
        const Canvas::Layer page(c, t, (1 - t) * page_dx_, (1 - t) * page_dy_);
        c.Clip(0, 96, kScreenW, kFooterY - 96);
        screen.Draw(c);
        c.Unclip();
    }
    DrawFooter(c);
    DrawHeader(c);

    if(screen.HasOverlay()) {
        if(!overlay_shown_) overlay_start_ = Now();
        c.SetEnter(EaseOut(Progress(overlay_start_, 0.32)));
        c.Veil(c.Enter());
        screen.DrawOverlay(c);
    }
    overlay_shown_ = screen.HasOverlay();
    if(about_stores_.Open()) DrawNotice(c);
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
    if(age > kToastTime) return;
    const float in = EaseOut(Progress(toast_start_, 0.45)), out = Progress(toast_start_, 0.25, kToastTime - 0.25);
    c.Capture();
    const Canvas::Layer slide(c, in * (1 - out), (1 - in) * 60 + out * out * 36);
    c.Shadow(1212, 108, 660, 72, 16, 24, 0.5f);
    c.Glass(1212, 108, 660, 72, 16, 0.6f);
    c.TextFit(1240, 124, 604, toast_, kSmall, kText);
    c.RoundRect(1228, 174, static_cast<s32>(628 * (1 - age / kToastTime)), 2, 1, kText2);
}

void MainLayout::DrawHeader(Canvas &c) {
    static constexpr const char *kLabels[] = {"nav.discover", "nav.games", "nav.ports", "nav.search", "nav.library"};
    static constexpr Icon kIcons[] = {Icon::Discover, Icon::Games, Icon::Ports, Icon::Search, Icon::Library, Icon::Downloads, Icon::Settings};
    c.DrawIcon(Icon::Logo, kMargin - 4, 22, 52, {255, 255, 255, 255});  // the only icon with its own colors
    s32 x = 104 + c.Text(104, 23, "NewBrew", kHead, kText) + 24;
    for(s32 i = 0; i < kLabeled; ++i) {
        tab_box_[i] = {x, 18, 68 + c.Width(tr(kLabels[i]), kBody) + 28, 60};
        x += tab_box_[i].w + 8;
    }
    // One pill that slides to the current tab.
    Box now = tab_box_[static_cast<s32>(tab_)];
    if(tab_ == Tab::Downloads && queue_.PendingCount() == 0) now.w = 64;  // no counter
    c.Glass(static_cast<s32>(pill_x_.To(static_cast<float>(now.x), 16)), now.y, static_cast<s32>(pill_w_.To(static_cast<float>(now.w), 16)), now.h, now.h / 2, 0.7f);
    for(s32 i = 0; i < kTabCount; ++i) {
        const Box &b = tab_box_[i];
        const float hot = c.Hot(0x7AB0 + static_cast<std::uint64_t>(i), i == static_cast<s32>(tab_));
        auto color = kText2;
        color.r = color.g = static_cast<u8>(motion::Lerp(kText2.r, kText.r, hot));
        color.b = static_cast<u8>(motion::Lerp(kText2.b, kText.b, hot));
        c.DrawIcon(kIcons[i], b.x + (i < kLabeled ? 24 : 16), 32, 32, color);
        if(i < kLabeled) c.Text(b.x + 68, 27, tr(kLabels[i]), kBody, color);
    }

    const std::size_t n = queue_.PendingCount();
    if(n == 0) return;
    c.RoundRect(1746, 28, 44, 40, 20, kText);
    c.TextCenter(1746, 28, 44, 40, n > 9 ? "9+" : std::to_string(n), kSmall, kOnLight);
    const auto active = queue_.Active();
    if(!active.empty() && active.front()->Overall() > 0) c.Bar(1704, 72, 80, 4, active.front()->Overall());
}

void MainLayout::DrawFooter(Canvas &c) {
    Hints hints = Current().GetHints();
    hints.push_back({std::string(glyph::L) + " " + glyph::R, tr("hints.tabs")});
    hints.push_back({glyph::Plus, tr("hints.exit")});
    s32 right = kRight;
    for(auto it = hints.rbegin(); it != hints.rend(); ++it)
        right -= c.TextRight(right, 1030, it->first + "  " + it->second, kSmall, kText2) + 36;
}

void MainLayout::DrawNotice(Canvas &c) {
    const float t = motion::EaseOut(motion::Progress(overlay_start_, 0.32));
    c.SetEnter(t);
    c.Veil(t);
    about_stores_.Draw(c);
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
