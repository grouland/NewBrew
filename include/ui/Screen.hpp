#pragma once

#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <app/Config.hpp>
#include <app/Updater.hpp>
#include <ui/Canvas.hpp>
#include <ui/CatalogStore.hpp>
#include <ui/CoverStore.hpp>
#include <ui/TransferQueue.hpp>

namespace pinx::ui {

enum class Tab : s32 { Discover = 0, Games, Ports, Search, Library, Downloads, Settings, Count };

class LibraryStore;

// What a screen may ask from MainLayout. Screens do not know each other.
class Shell {
    public:
        virtual ~Shell() = default;
        virtual void GoTo(Tab tab) = 0;
        virtual void GoBack() = 0;  // to the previous tab
        virtual void OpenDetails(const EntryRef &entry) = 0;
        virtual void CloseDetails() = 0;
        // Closes the app and starts an installed game; asks first when something is running.
        virtual void Launch(const EntryRef &title) = 0;
        // Closes the app to put the downloaded version in its place.
        virtual void ApplyUpdate() = 0;
        virtual void Toast(const std::string &text) = 0;
        virtual void LanguageChanged() = 0;
};

struct Services {
    pinx::app::Config *config;
    CatalogStore      *catalog;
    CoverStore        *covers;
    TransferQueue     *queue;
    LibraryStore      *library;
    pinx::app::Updater *updater;
    Shell             *shell;
};

// Buttons already joined by MainLayout: the sticks arrive as the D-pad.
namespace key {
constexpr u64 A = HidNpadButton_A, B = HidNpadButton_B, X = HidNpadButton_X, Y = HidNpadButton_Y;
constexpr u64 Up = HidNpadButton_Up, Down = HidNpadButton_Down, Left = HidNpadButton_Left, Right = HidNpadButton_Right;
constexpr u64 ZL = HidNpadButton_ZL, ZR = HidNpadButton_ZR;
}

namespace glyph {
constexpr const char *A = "\xEE\x82\xA0", *B = "\xEE\x82\xA1", *X = "\xEE\x82\xA2", *Y = "\xEE\x82\xA3";
constexpr const char *L = "\xEE\x82\xA4", *R = "\xEE\x82\xA5", *ZL = "\xEE\x82\xA6", *ZR = "\xEE\x82\xA7";
constexpr const char *Plus = "\xEE\x82\xB5", *Minus = "\xEE\x82\xB6";
}

struct Box {
    s32 x = 0, y = 0, w = 0, h = 0;
    bool Has(s32 px, s32 py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

using Hints = std::vector<std::pair<std::string, std::string>>;  // glyphs, text

// A screen paints itself on every frame and answers to discrete events. It
// keeps no Plutonium elements.
class Screen {
    public:
        explicit Screen(const Services &sv) : sv_(sv) {}
        virtual ~Screen() = default;

        virtual void OnEnter() {}
        virtual void Tick() {}
        virtual void Draw(Canvas &c) = 0;
        // Panels over the header and the footer. While one is open the screen
        // gets every button, including L and R.
        virtual bool HasOverlay() const { return false; }
        virtual void DrawOverlay(Canvas &) {}

        virtual void OnButton(u64 k) = 0;               // one or more key:: bits
        virtual void OnTap(s32 x, s32 y) = 0;
        virtual void OnDrag(s32 /*dx*/, s32 /*dy*/) {}  // whole steps; +1 = next items
        virtual Hints GetHints() const = 0;

        // The item whose cover lights the background; nullptr keeps the last one.
        virtual EntryRef Ambient() const { return nullptr; }
        virtual float    AmbientLevel() const { return 0.5f; }

    protected:
        Services sv_;
};

// ---- Pieces shared by the screens -------------------------------------------

enum class ButtonStyle { Primary, Secondary, Disabled };
void DrawButton(Canvas &c, const Box &b, const std::string &label, ButtonStyle style, bool focused);
// Glass pill: an action, or one of a group (On is the chosen one).
enum class PillStyle { Action, Off, On };
void DrawPill(Canvas &c, const Box &b, const std::string &label, PillStyle style = PillStyle::Action, bool focused = false);
// Glass row or block that lights up with the focus.
void DrawTile(Canvas &c, const Box &b, s32 radius, bool focused);

// Cover with its placeholder; it appears gradually once loaded.
void DrawCover(Canvas &c, CoverStore &covers, const Entry &e, const Box &b, s32 radius,
               CoverStore::Size size = CoverStore::Size::Thumb);
// Cover of a grid or row: with the focus it rises and light crosses it.
void DrawCard(Canvas &c, CoverStore &covers, const Entry &e, const Box &b, s32 radius, bool focused);
// The blurred cover, asked only when the cover itself is already here.
SDL_Texture *BlurOf(CoverStore &covers, const std::string &url);
// Lifts and reveals the |i|-th block of something that opened at |start|.
Canvas::Layer Rise(Canvas &c, double start, int i, float dy = 26);

// Question over the screen: a list of buttons, the last one being the way out
// that changes nothing. It starts focused; B or a touch outside mean the same.
class Dialog {
    public:
        bool Open() const { return !options_.empty(); }
        // |answer| gets the index of the button; it is not called for the last one.
        void Ask(std::string title, std::string text, std::vector<std::string> options, std::function<void(s32)> answer);
        void Close() { options_.clear(); }
        void OnButton(u64 k);
        void OnTap(s32 x, s32 y);
        void Draw(Canvas &c);

    private:
        std::string title_, text_;
        std::vector<std::string> options_;
        std::function<void(s32)> answer_;
        s32 sel_ = 0;
        Box area_;  // as last drawn: it follows the text
        Box Button(s32 i) const;
        void Pick(s32 i);
};

// Centered message for empty, error and not-configured states. The button, if
// any, sits at kMessageButton and has the focus.
constexpr Box kMessageButton{730, 590, 460, 72};
void DrawMessage(Canvas &c, const std::string &title, const std::string &text, const std::string &button);

// A horizontal row of covers: Discover and Search.
struct Rail {
    static constexpr s32 kStep = 252, kSize = 228, kCoverDy = 64, kNameDy = 300, kVisible = 7;
    std::string           title;
    std::vector<EntryRef> items;
    s32 sel = 0, first = 0;
    mutable motion::Glide scroll;
    s32 total = 0;  // matches in the catalog, when |items| holds only the first ones

    void Draw(Canvas &c, CoverStore &covers, s32 y0, bool focused, const std::string &empty_text = "") const;
    bool Move(s32 d);        // false at the ends
    void Scroll(s32 d);      // by touch: the selection follows
    EntryRef Hit(s32 y0, s32 x, s32 y);  // selects and returns the touched item
};

std::string JoinDot(std::initializer_list<std::string> parts);  // skips empty ones
std::string KindName(Source s);
std::string ErrorText(CatalogStore::Error error, const std::string &detail);
std::string FormatDate(std::uint64_t yyyymmdd);                 // "" when invalid
std::string FormatSpeed(double bytes_per_second);
std::string FormatTime(double seconds);
std::string DestinationName(bool nand);
std::string TargetName(bool nand);  // where a package goes: in an emulator, the games folder

struct SpaceInfo { bool ok = false; std::uint64_t free = 0, total = 0; };
SpaceInfo ReadSpace(bool nand);

// Console keyboard. Blocks until it is closed; empty optional when canceled.
std::optional<std::string> AskText(const std::string &header, const std::string &initial, u32 max_length, bool secret = false);

}
