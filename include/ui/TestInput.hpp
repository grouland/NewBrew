#pragma once

// Scripted input and screenshots for emulator tests. Empty unless the app is
// built with DEFINES=-DPNX_TEST_INPUT, which releases never use. Commands are
// read from sdmc:/switch/NewBrew/teste.txt; see contexto.md, section 11.
#ifdef PNX_TEST_INPUT

#include <cstdio>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <SDL2/SDL.h>
#include <pu/Plutonium>

#include <ui/Motion.hpp>

namespace pinx::ui {

class TestInput {
    public:
        // Runs at the very end of a clean exit: proof that nothing hung or crashed.
        ~TestInput() { std::ofstream("sdmc:/switch/NewBrew/teste_fim.txt", std::ios::app) << "saida limpa\n"; }
        static TestInput &Get() { static TestInput t; return t; }

        void Next(u64 &kd, u64 &kh, pu::ui::TouchPoint &tp) {
            const u64 now = armTicksToNs(armGetSystemTick());
            if(last_ && now - last_ > worst_) worst_ = now - last_;
            if(last_ && now - last_ > 25000000) ++slow_;
            last_ = now;
            ++frames_;

            kd = kh = 0;
            tp = {};
            if(wait_ > 0) { --wait_; Hold(kh, tp); return; }
            held_ = 0;
            touching_ = false;
            if(pos_ >= cmd_.size()) return;
            const std::string c = cmd_[pos_++];
            const auto colon = c.find(':');
            const std::string op = c.substr(0, colon), arg = colon == std::string::npos ? "" : c.substr(colon + 1);
            int a = 0, b = 0, d = 0, e = 0;
            if(op == "W") wait_ = std::stoi(arg);
            else if(op == "SHOT") { shot_ = arg; wait_ = 2; }
            // One picture, at half the size, every N frames; 0 stops. The clock of the
            // animations follows the frames, however long each one takes to be saved.
            else if(op == "REC") { rec_ = std::stoi(arg); if(rec_ > 0 && motion::test_clock < 0) motion::test_clock = motion::Now(); }
            else if(op == "TXT") { texts_.push_back(arg); }
            else if(op == "STAT") { worst_ = 0; slow_ = 0; frames_ = 0; }
            else if(op == "END") End();
            else if(op == "HOLD") { const auto p = arg.find(':'); kd = held_ = Button(arg.substr(0, p)); kh = kd; wait_ = std::stoi(arg.substr(p + 1)); }
            else if(op == "TAP" && std::sscanf(arg.c_str(), "%d,%d", &a, &b) == 2) { Touch(a, b, a, b, 4); }
            else if(op == "DRAG" && std::sscanf(arg.c_str(), "%d,%d,%d,%d", &a, &b, &d, &e) == 4) { Touch(a, b, d, e, 30); }
            else if((kd = Button(op))) { kh = kd; gap_ = true; wait_ = 6; }
        }

        std::optional<std::string> NextText() {
            if(texts_.empty()) return std::nullopt;
            std::string t = texts_.front();
            texts_.erase(texts_.begin());
            for(char &c : t) if(c == '_') c = ' ';
            return t;
        }

        void AfterDraw() {
            if(motion::test_clock >= 0) motion::test_clock += 1.0 / 60;
            const bool record = rec_ > 0 && ++rec_frame_ % rec_ == 0;
            if(shot_.empty() && !record) return;
            SDL_Renderer *r = pu::ui::render::GetMainRenderer();
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 1920, 1080, 32, SDL_PIXELFORMAT_RGBA32);
            // In strips: the emulator returns only the first 480 columns of a wide read.
            bool ok = true;
            for(int x = 0; x < 1920; x += 480) {
                const SDL_Rect strip{x, 0, 480, 1080};
                ok = SDL_RenderReadPixels(r, &strip, SDL_PIXELFORMAT_RGBA32, static_cast<Uint8 *>(s->pixels) + x * 4, s->pitch) == 0 && ok;
            }
            if(ok && record) SaveHalf(s);
            if(ok && !shot_.empty()) SDL_SaveBMP(s, ("sdmc:/switch/NewBrew/teste_" + shot_ + ".bmp").c_str());
            SDL_FreeSurface(s);
            shot_.clear();
            last_ = 0;
        }

    private:
        std::vector<std::string> cmd_, texts_;
        std::size_t pos_ = 0;
        int  wait_ = 0, tx0_ = 0, ty0_ = 0, tx1_ = 0, ty1_ = 0, tlen_ = 1;
        bool gap_ = false, touching_ = false;
        u64  held_ = 0, last_ = 0, worst_ = 0, slow_ = 0, frames_ = 0;
        std::string shot_;
        int  rec_ = 0, rec_frame_ = 0, rec_saved_ = 0;

        void SaveHalf(SDL_Surface *s) {
            SDL_Surface *h = SDL_CreateRGBSurfaceWithFormat(0, s->w / 2, s->h / 2, 24, SDL_PIXELFORMAT_BGR24);
            for(int y = 0; y < h->h; ++y) {
                const Uint8 *a = static_cast<const Uint8 *>(s->pixels) + 2 * y * s->pitch, *b = a + s->pitch;
                Uint8 *to = static_cast<Uint8 *>(h->pixels) + y * h->pitch;
                for(int x = 0; x < h->w; ++x, a += 8, b += 8, to += 3)
                    for(int c = 0; c < 3; ++c) to[2 - c] = static_cast<Uint8>((a[c] + a[c + 4] + b[c] + b[c + 4] + 2) / 4);
            }
            char name[64];
            std::snprintf(name, sizeof(name), "sdmc:/switch/NewBrew/teste_rec%04d.bmp", rec_saved_++);
            SDL_SaveBMP(h, name);
            SDL_FreeSurface(h);
        }

        TestInput() {
            std::ifstream in("sdmc:/switch/NewBrew/teste.txt");
            for(std::string t; in >> t;) cmd_.push_back(t);
        }
        void Hold(u64 &kh, pu::ui::TouchPoint &tp) {
            kh = held_;
            if(touching_ && wait_ >= 0) {
                const int i = tlen_ - wait_;
                tp = pu::ui::TouchPoint(tx0_ + (tx1_ - tx0_) * i / tlen_, ty0_ + (ty1_ - ty0_) * i / tlen_);
                if(wait_ == 0) { touching_ = false; wait_ = 4; }
            }
        }
        void Touch(int x0, int y0, int x1, int y1, int n) {
            tx0_ = x0; ty0_ = y0; tx1_ = x1; ty1_ = y1; tlen_ = wait_ = n; touching_ = true;
        }
        void End() {
            std::ofstream out("sdmc:/switch/NewBrew/teste_fim.txt");
            out << "quadros=" << frames_ << " lentos(>25ms)=" << slow_ << " pior_ms=" << worst_ / 1000000 << "\n";
        }
        static u64 Button(const std::string &n) {
            static const std::map<std::string, u64> k = {
                {"A", HidNpadButton_A}, {"B", HidNpadButton_B}, {"X", HidNpadButton_X}, {"Y", HidNpadButton_Y},
                {"L", HidNpadButton_L}, {"R", HidNpadButton_R}, {"ZL", HidNpadButton_ZL}, {"ZR", HidNpadButton_ZR},
                {"UP", HidNpadButton_Up}, {"DOWN", HidNpadButton_Down}, {"LEFT", HidNpadButton_Left}, {"RIGHT", HidNpadButton_Right},
                {"PLUS", HidNpadButton_Plus}, {"MINUS", HidNpadButton_Minus}, {"SLEFT", HidNpadButton_StickLLeft}, {"LS", HidNpadButton_StickL}, {"RS", HidNpadButton_StickR}};
            const auto it = k.find(n);
            return it == k.end() ? 0 : it->second;
        }
};

}

#endif
