#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <SDL2/SDL.h>
#include <switch.h>

namespace pinx::ui {

// Cover art. Screens ask for what they are showing, every frame, and get null
// until it is ready. The request list is rebuilt on each frame, so scrolling
// past a cover drops it. Download, decoding and shrinking run on threads; the
// UI thread only uploads a couple of finished textures per frame.
//
// "title:" and an ID in hexadecimal is the icon of an installed game;
// "nro:" and a path, the one of a homebrew on the card.
// The original files stay in sdmc:/switch/NewBrew/icons, named after the URL.
class CoverStore {
    public:
        // The image itself, of a "title:" or of a "nro:"; "" without one. Reads the console: call from a worker.
        static std::string InstalledIcon(const std::string &url);

        enum class Size : u8 { Thumb, Large, Blur, Screenshot, Shot };  // screenshots keep their proportions; Shot is a small one

        CoverStore();
        ~CoverStore() { Stop(); }

        // Ask for the visible covers first and the next ones after them: the
        // call order is the loading priority.
        SDL_Texture *Get(const std::string &url, Size size);
        bool Failed(const std::string &url, Size size) const;
        // It was tried and there is none so far: stays true while it is tried again.
        bool Missed(const std::string &url, Size size) const;
        SDL_Texture *Ready(const std::string &url, Size size);  // only if it is here: asks for nothing
        // 0..1 in the first moments of a cover on screen.
        float Fade(const std::string &url, Size size) const;
        void EndFrame();

        // One worker instead of two while something is being transferred: the
        // console has few network sessions to share.
        void SetLight(bool on) { light_.store(on); }

        void Stop();     // cancels and joins the workers
        void Release();  // frees the textures; before the renderer is finalized

    private:
        struct Item {
            SDL_Texture  *tex   = nullptr;
            std::uint32_t used  = 0;
            double        born  = 0;
            std::uint32_t tries = 0;
            std::uint32_t retry = 0;  // frame after which a failed cover is asked again
        };
        struct Request { std::string key, url; Size size; };
        struct Decoded { std::string key; s32 w = 0, h = 0; std::vector<std::uint8_t> rgba; };

        std::uint32_t frame_ = 1;
        std::unordered_map<std::string, Item> items_;
        std::vector<Request> wanted_;

        std::mutex              mtx_;
        std::condition_variable cv_;
        std::vector<Request>            queue_;
        std::unordered_set<std::string> busy_;
        std::vector<Decoded>            done_;
        std::atomic<bool>               stop_{false}, light_{false};
        std::atomic<int>                next_worker_{0};
        std::mutex                      log_mtx_;
        std::unordered_set<std::string> logged_;           // servers already in the log of this session
        std::unordered_set<std::string> away_;             // did not answer when others did
        std::array<Thread, 2>           threads_{};
        std::array<bool, 2>             started_{};

        static void Worker(void *arg);
        void Run();
        bool Load(const Request &r, Decoded &out);
        bool Fetch(const std::string &url, const std::string &path, const Request &r, Decoded &out, bool *silent = nullptr);  // |silent|: no answer at all
        bool Away(const std::string &url);
        void Log(const std::string &url, const std::string &error);
};

}
