#pragma once

#include <pu/Plutonium>

// Every color, font size and shared measure of the interface. Screens never
// declare colors of their own. See design.md, sections 2 and 3.
namespace pinx::ui::theme {

using pu::ui::Color;

constexpr Color kBg         = {   0,   0,   0, 255 };
constexpr Color kSurface    = {  23,  23,  26, 255 };
constexpr Color kSurfaceLow = {  13,  13,  15, 255 };
constexpr Color kRaised     = {  33,  33,  37, 255 };
constexpr Color kTrack      = {  43,  43,  48, 255 };
constexpr Color kText       = { 242, 242, 243, 255 };
constexpr Color kText2      = { 163, 163, 171, 255 };
constexpr Color kText3      = { 138, 138, 148, 255 };
constexpr Color kOnLight    = {  13,  13,  15, 255 };
constexpr Color kOk         = {  63, 185,  80, 255 };
constexpr Color kWarn       = { 210, 153,  34, 255 };
constexpr Color kErr        = { 248,  81,  73, 255 };
constexpr Color kDim        = {   0,   0,   0, 170 };

// Font sizes, in pixels. Canvas::LineHeight has the line reserved for each.
constexpr s32 kSmall = 27, kBody = 30, kHead = 37, kTitle = 45, kHuge = 56;

constexpr s32 kScreenW = 1920, kScreenH = 1080;
constexpr s32 kMargin  = 48;                    // content spans x 48..1872
constexpr s32 kRight   = kScreenW - kMargin;
constexpr s32 kFooterY = 1016;

}
