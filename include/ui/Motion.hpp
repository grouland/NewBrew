#pragma once

#include <algorithm>
#include <cmath>

#include <SDL2/SDL.h>

// Time and curves of the interface. Everything runs on the clock, not on the
// frame count, so a slow frame never makes an animation longer.
namespace pinx::ui::motion {

#ifdef PNX_TEST_INPUT
inline double test_clock = -1;  // while recording, each frame lasts the same: see TestInput
inline double Now() { return test_clock >= 0 ? test_clock : static_cast<double>(SDL_GetTicks64()) / 1000.0; }
#else
inline double Now() { return static_cast<double>(SDL_GetTicks64()) / 1000.0; }
#endif

// 0..1 of |duration| seconds since |start|.
inline float Progress(double start, double duration, double delay = 0) {
    return static_cast<float>(std::clamp((Now() - start - delay) / duration, 0.0, 1.0));
}
// Fast start and long landing: what enters or moves.
inline float EaseOut(float t) { const float u = 1 - t; return 1 - u * u * u * u; }
inline float EaseInOut(float t) { return t * t * (3 - 2 * t); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }

// Follows a target that may change at any moment: scrolling, the header pill.
struct Glide {
    float  v = 0;
    double last = -1;

    void Snap(float to) { v = to; last = Now(); }
    float To(float to, float speed = 14) {
        const double now = Now();
        // First use, or back on screen after a while: no travel to show.
        if(last < 0 || now - last > 0.5) v = to;
        else v += (to - v) * (1 - std::exp(-speed * static_cast<float>(now - last)));
        if(std::fabs(to - v) < 0.5f) v = to;
        last = now;
        return v;
    }
};

}
