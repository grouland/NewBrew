#pragma once

#include <pu/Plutonium>

// Every color, font size and shared measure of the interface. Screens never
// declare colors of their own. See design.md, sections 2 and 3.
namespace pinx::ui::theme {

using pu::ui::Color;

constexpr Color kBg         = {   0,   0,   0, 255 };
constexpr Color kRaised     = {  33,  33,  37, 255 };
// Instead of a cover that does not exist, from top to bottom.
constexpr Color kNoCoverTop = {  42,  42,  48, 255 }, kNoCoverEnd = {  23,  23,  26, 255 };
constexpr Color kText       = { 242, 242, 243, 255 };
constexpr Color kText2      = { 163, 163, 171, 255 };
constexpr Color kText3      = { 138, 138, 148, 255 };
constexpr Color kOnLight    = {  13,  13,  15, 255 };
constexpr Color kOk         = {  63, 185,  80, 255 };
constexpr Color kWarn       = { 210, 153,  34, 255 };
constexpr Color kErr        = { 248,  81,  73, 255 };

// Font sizes, in pixels. Canvas::LineHeight has the line reserved for each.
constexpr s32 kBadge = 24, kSmall = 27, kBody = 30, kHead = 37, kTitle = 45, kHuge = 56;

constexpr s32 kScreenW = 1920, kScreenH = 1080;
constexpr s32 kMargin  = 48;                    // left side of the content
constexpr s32 kFooterY = 1016;                  // of the screen, not of the page

// Where the screens draw: from x 48 and y 96, whatever the style of the menu. With the
// side menu MainLayout moves the page by |dx| and |dy|, and only its right and bottom
// edges change. Panels over the page (DrawOverlay) use the whole screen.
struct Page { s32 dx, dy, right, bottom; };
constexpr Page kUnderTitles{0, 0, kScreenW - kMargin, kFooterY};
constexpr Page kBesideMenu{64, -80, 1824, kFooterY + 80};
inline Page current_page = kUnderTitles;  // set by MainLayout before each frame
inline s32 Right()  { return current_page.right; }
inline s32 Bottom() { return current_page.bottom; }

}
