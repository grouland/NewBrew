#include <ui/MainLayout.hpp>

#include <algorithm>
#include <cstdlib>

#include <app/I18n.hpp>
#include <ui/BrowseTab.hpp>
#include <ui/DiscoverTab.hpp>
#include <ui/MainApplication.hpp>
#include <ui/QueueTab.hpp>
#include <ui/SearchTab.hpp>
#include <ui/SettingsTab.hpp>
#include <ui/TestInput.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;

namespace {

constexpr s32 kDragStep = 200, kTapSlack = 24, kToastFrames = 180;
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

    const Services sv{app_->GetConfig(), &catalog_, &covers_, &queue_, this};
    tabs_[0] = std::make_unique<DiscoverTab>(sv);
    tabs_[1] = std::make_unique<BrowseTab>(sv, Source::Games);
    tabs_[2] = std::make_unique<BrowseTab>(sv, Source::Ports);
    tabs_[3] = std::make_unique<SearchTab>(sv);
    tabs_[4] = std::make_unique<QueueTab>(sv);
    tabs_[5] = std::make_unique<SettingsTab>(sv);
    details_ = std::make_unique<DetailsTab>(sv);

    canvas_ = Canvas::New([this](Canvas &c) { Draw(c); });
    this->Add(canvas_);

    catalog_.Reload(Source::Games);
    catalog_.Reload(Source::Ports);

    this->SetOnInput([this](const u64 kd, const u64, const u64 kh, const pu::ui::TouchPoint tp) {
        OnInput(kd, kh, tp);
    });
}

// ---- Shell --------------------------------------------------------------------

void MainLayout::GoTo(Tab tab) {
    in_details_ = false;
    if(tab == tab_) return;
    previous_ = tab_;
    tab_ = tab;
    tabs_[static_cast<s32>(tab)]->OnEnter();
}

void MainLayout::OpenDetails(const EntryRef &entry) {
    details_->Open(entry);
    in_details_ = true;
}

void MainLayout::Toast(const std::string &text) {
    toast_        = text;
    toast_frames_ = kToastFrames;
}

void MainLayout::LanguageChanged() {
    pinx::i18n::Init(app_->GetConfig()->language);
    // Discover and Search keep translated row titles.
    tabs_[0] = std::make_unique<DiscoverTab>(Services{app_->GetConfig(), &catalog_, &covers_, &queue_, this});
    tabs_[3] = std::make_unique<SearchTab>(Services{app_->GetConfig(), &catalog_, &covers_, &queue_, this});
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
    Current().Tick();
    if(toast_frames_ > 0) --toast_frames_;
}

void MainLayout::OnButtons(u64 k) {
    if(exit_open_) {
        if(k & (key::Left | key::Right)) exit_yes_ = (k & key::Left) != 0;
        else if(k & (key::B | HidNpadButton_Plus)) exit_open_ = false;
        else if(k & key::A) { exit_open_ = false; if(exit_yes_) Exit(); }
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
        if(!dragged_ || exit_open_) return;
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
        if(kExitYes.Has(x, y)) { exit_open_ = false; Exit(); }
        else if(kExitNo.Has(x, y) || !kDialog.Has(x, y)) exit_open_ = false;
        return;
    }
    if(!Current().HasOverlay()) {
        for(s32 i = 0; i < kTabCount; ++i) if(tab_box_[i].Has(x, y)) { GoTo(static_cast<Tab>(i)); return; }
    }
    Current().OnTap(x, y);
}

// ---- Exit ---------------------------------------------------------------------

void MainLayout::AskExit() {
    if(queue_.PendingCount() == 0) { Exit(); return; }
    exit_open_ = true;
    exit_yes_  = false;
}

void MainLayout::Exit() {
    closing_ = true;
    queue_.CancelAll();
    // The threads use the network, which main() closes right after the window.
    catalog_.Stop();
    covers_.Stop();
    app_->FadeOut();
    canvas_->Release();
    covers_.Release();
    app_->Close();
}

// ---- Drawing ------------------------------------------------------------------

void MainLayout::Draw(Canvas &c) {
    Screen &screen = Current();
    screen.Draw(c);
    DrawFooter(c);
    DrawHeader(c);
    if(screen.HasOverlay()) screen.DrawOverlay(c);
    if(exit_open_) DrawExit(c);
    if(toast_frames_ > 0) {
        c.RoundRect(1212, 104, 660, 64, 12, kRaised);
        c.TextFit(1236, 118, 612, toast_, kSmall, kText);
    }
    covers_.SetLight(queue_.PendingCount() > 0);
    covers_.EndFrame();
#ifdef PNX_TEST_INPUT
    TestInput::Get().AfterDraw();
#endif
}

void MainLayout::DrawHeader(Canvas &c) {
    static constexpr const char *kLabels[] = {"nav.discover", "nav.games", "nav.ports", "nav.search"};
    c.Rect(0, 0, kScreenW, 96, kBg);
    c.DrawIcon(Icon::Logo, kMargin - 4, 22, 52, {255, 255, 255, 255});  // the only icon with its own colors
    s32 x = 104 + c.Text(104, 23, "NewBrew", kHead, kText) + 24;
    for(s32 i = 0; i < kTabCount; ++i) {
        Box &b = tab_box_[i];
        if(i < 4) {
            b = {x, 18, 68 + c.Width(tr(kLabels[i]), kBody) + 28, 60};
            x += b.w + 8;
        }
        const bool on = i == static_cast<s32>(tab_);
        const auto color = on ? kText : kText2;
        if(on) c.RoundRect(b.x, b.y, b.w, b.h, b.h / 2, kRaised);
        c.DrawIcon(static_cast<Icon>(i), b.x + (i < 4 ? 24 : 16), 32, 32, color);
        if(i < 4) c.Text(b.x + 68, 27, tr(kLabels[i]), kBody, color);
    }

    const std::size_t n = queue_.PendingCount();
    if(n == 0) return;
    c.RoundRect(1746, 28, 44, 40, 20, kText);
    c.TextCenter(1746, 28, 44, 40, n > 9 ? "9+" : std::to_string(n), kSmall, kOnLight);
    const auto active = queue_.Active();
    if(!active.empty() && active.front()->total > 0) c.Bar(1704, 72, 80, 4, active.front()->Ratio());
}

void MainLayout::DrawFooter(Canvas &c) {
    c.Rect(0, kFooterY, kScreenW, kScreenH - kFooterY, kBg);
    Hints hints = Current().GetHints();
    hints.push_back({std::string(glyph::L) + " " + glyph::R, tr("hints.tabs")});
    hints.push_back({glyph::Plus, tr("hints.exit")});
    s32 right = kRight;
    for(auto it = hints.rbegin(); it != hints.rend(); ++it)
        right -= c.TextRight(right, 1030, it->first + "  " + it->second, kSmall, kText2) + 36;
}

void MainLayout::DrawExit(Canvas &c) {
    c.Rect(0, 0, kScreenW, kScreenH, kDim);
    c.RoundRect(kDialog.x, kDialog.y, kDialog.w, kDialog.h, 16, kSurface);
    c.TextFit(608, 412, 704, tr("exit.title"), kTitle, kText);
    c.TextWrap(608, 484, 704, 2, tr("exit.text"), kBody, kText);
    DrawButton(c, kExitYes, tr("exit.yes"), ButtonStyle::Secondary, exit_yes_, kSurface);
    DrawButton(c, kExitNo, tr("exit.no"), ButtonStyle::Primary, !exit_yes_, kSurface);
}

}
