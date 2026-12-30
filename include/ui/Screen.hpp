#pragma once

#include <algorithm>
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

enum class Tab : s32 { Discover = 0, Games, Ports, Homebrew, Library, Search, Downloads, Settings, Count };

class LibraryStore;
class UpdateStore;
class WebPanel;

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
        // Until something is pressed or touched, or the queue ends.
        virtual void TurnScreenOff() = 0;
        virtual void Toast(const std::string &text) = 0;
        virtual void LanguageChanged() = 0;
        virtual void StoresChanged() = 0;  // the list in the settings, by a browser
};

struct Services {
    pinx::app::Config *config;
    CatalogStore      *catalog;
    CoverStore        *covers;
    TransferQueue     *queue;
    LibraryStore      *library;
    UpdateStore       *updates;
    pinx::app::Updater *updater;
    Shell             *shell;
    WebPanel          *web = nullptr;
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
constexpr const char *Plus = "\xEE\x82\xB5", *Minus = "\xEE\x82\xB6", *StickL = "\xEE\x83\x84";  // the stick, pressed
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
// A word on the corner of a cover at |x|, |y|. |light|: it asks for something to be done.
void DrawBadge(Canvas &c, s32 x, s32 y, const std::string &text, bool light = false);
void DrawScore(Canvas &c, const Box &cover, const Entry &e);  // of the critics, in the other corner; nothing without one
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
// any, sits at MessageButton() and has the focus.
inline Box MessageButton() { return {(theme::kMargin + theme::Right()) / 2 - 230, 590, 460, 72}; }
void DrawMessage(Canvas &c, const std::string &title, const std::string &text, const std::string &button, bool focused = true);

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

// |q| at the start of a word: "acao" finds the genre "Ação", not "Simulação". Both folded.
bool StartsWord(const std::string &hay, const std::string &q);
// In a search, with |q| from Fold(): 0 at the start of the name, 1 in it, 2 in the rest, -1 nowhere.
int SearchRank(const Entry &e, const std::string &q);

// Order of a grid. Items without the sorted field always go last. The same score, or none,
// leaves the newest first; everything else that ties goes by name.
enum class SortBy : s32 { NameAsc, NameDesc, Newest, Oldest, Largest, Smallest, BestRated, WorstRated, Count };
const char *SortKey(SortBy s);

// |entry| gives the Entry of an item of the list, and |date| a number that grows with time.
template <class T, class EntryOf, class DateOf>
void SortGrid(std::vector<T> &list, SortBy by, EntryOf entry, DateOf date) {
    std::stable_sort(list.begin(), list.end(), [&](const T &a, const T &b) {
        const Entry &x = entry(a), &y = entry(b);
        if(by == SortBy::NameAsc)  return x.key < y.key;
        if(by == SortBy::NameDesc) return x.key > y.key;
        const bool dates = by == SortBy::Newest || by == SortBy::Oldest;
        const bool rated = by == SortBy::BestRated || by == SortBy::WorstRated;
        const std::uint64_t m = dates ? date(a) : rated ? x.score : x.size, n = dates ? date(b) : rated ? y.score : y.size;
        if((m == 0) != (n == 0)) return n == 0;
        if(m != n) return by == SortBy::Newest || by == SortBy::Largest || by == SortBy::BestRated ? m > n : m < n;
        if(rated && date(a) != date(b)) return date(a) > date(b);
        return x.key < y.key;
    });
}

// Six square covers in the width of the page, with two lines of text under each.
struct Grid {
    static constexpr s32 kCols = 6, kRows = 2, kY = 208, kGap = 36;
    static s32 Cell()  { return (theme::Right() - theme::kMargin - kGap * (kCols - 1)) / kCols; }
    static s32 StepX() { return Cell() + kGap; }
    static s32 StepY() { return Cell() + 110; }
    // The bar on the right, for |rows| scrolled by |off| pixels.
    static void DrawScroll(Canvas &c, s32 rows, s32 off);
};

// Over a grid, on the right: the search field, the button that clears it and the
// filters. Of the three only the filters have a shortcut, X; up from the first row
// gets to them, and touch does too.
class GridBar {
    public:
        static Box FieldBox()   { return {theme::Right() - 872, 116, 568, 60}; }
        static Box ClearBox()   { return {theme::Right() - 448, 124, 136, 44}; }
        static Box FiltersBox() { return {theme::Right() - 288, 116, 288, 60}; }
        enum class Action { None, Changed, Filters };  // Changed: the text is another

        const std::string &Text() const { return text_; }
        void SetText(const std::string &text);
        bool Matches(const Entry &e) const { return text_.empty() || e.key.find(folded_) != std::string::npos || StartsWord(e.hay, folded_); }

        bool   Focused() const { return focus_ != Part::None; }
        bool   AtStart() const { return focus_ == Part::Field; }
        void   Enter() { focus_ = Part::Field; }
        void   Leave() { focus_ = Part::None; }
        Action OnButton(u64 k);  // while focused; down and B leave it
        Action OnTap(s32 x, s32 y);
        Hints  GetHints() const;
        void   Draw(Canvas &c, const std::string &filters, bool covered) const;

    private:
        enum class Part { None, Field, Clear, Filters } focus_ = Part::None;
        std::string text_, folded_;
        Action Type();
        Action Use(Part p);
};

// Panel on the right with what can be marked, in tabs: the filters and the order.
class FilterPanel {
    public:
        struct Option { std::string label; s32 count = -1; bool on = false; };  // negative: no count
        struct Page {
            std::string         name;
            std::vector<Option> options;
            bool                single = false;  // one at a time
            std::string         empty = {};      // said when there are no options
            std::string         reset = {};      // label of the button that undoes the choices; "" = no button
        };

        bool Open() const { return !pages_.empty(); }
        // |make| describes the panel, again after each change.
        void Show(std::function<std::vector<Page>()> make, std::function<void(s32 page, s32 option)> pick, std::function<void(s32 page)> reset);
        void Close() { pages_.clear(); }
        void Refresh();
        void OnButton(u64 k);
        void OnTap(s32 x, s32 y);
        void OnDrag(s32 dy);
        void Draw(Canvas &c);

    private:
        static constexpr s32 kX = 1232, kRows = 10, kRowH = 72, kRowY = 212;
        static constexpr Box kReset{1280, 944, 288, 64}, kDone{1584, 944, 288, 64};
        std::function<std::vector<Page>()> make_;
        std::function<void(s32, s32)>      pick_;
        std::function<void(s32)>           reset_;
        std::vector<Page> pages_;
        s32 page_ = 0, sel_ = 0, top_ = 0;

        Box  PageBox(s32 i) const;
        void SetPage(s32 i);
        void Pick(s32 i);
        void Reset();
};

FilterPanel::Page OrderPage(SortBy now, bool rated = false);  // |rated|: also by the score of the critics

std::string JoinDot(std::initializer_list<std::string> parts);  // skips empty ones
std::string KindName(Source s);
std::string TabName(Source s);
std::string ErrorText(CatalogStore::Error error, const std::string &detail);
// Why an item failed, what to do about it, and the technical detail.
std::string ProblemText(pinx::app::Problem problem);
std::string ProblemHelp(pinx::app::Problem problem);
std::string NoticesText(const Transfer &t);  // of an installation; "" when there are none
// A line about something, and how it is to be read.
struct Said {
    enum class Tone { Plain, Good, Warn, Bad } tone = Tone::Plain;
    std::string text;
};
Canvas::Color ToneColor(Said::Tone tone);
Said StatusOf(const Transfer &t);            // of what is being done now, and where it goes
Said DetailOf(const Transfer &t);            // of what waits or has ended
std::vector<std::string> StepNames(const Transfer &t);  // what it goes through and, last, how it ends
std::string PercentText(const Transfer &t);  // "Instalando 42%"
std::string BusyText(const CatalogStore &catalog);     // what is being asked of the stores; only while Busy()
Said        TroubleText(const CatalogStore &catalog);  // of the ones that did not answer; "" when all did
// What an item of a store already is here: "queued", "installed", "downloaded", "update" or "".
std::string BadgeKey(const Services &sv, const Entry &e);
std::string Sentence(std::string text);      // with a capital at the start
std::string FormatDate(std::uint64_t yyyymmdd);                 // "" when invalid
std::string FormatDay(std::uint64_t seconds);                   // since 1970, in the time zone of the console
std::string FormatSpeed(double bytes_per_second);
std::string FormatTime(double seconds);
std::string DestinationName(bool nand);
std::string TargetName(bool nand);  // where a package goes: in an emulator, the games folder

struct SpaceInfo { bool ok = false; std::uint64_t free = 0, total = 0; };
SpaceInfo ReadSpace(bool nand);

struct BatteryInfo { bool ok = false, charging = false; s32 percent = 0; };
const BatteryInfo &Battery();  // read again every 2 seconds; only on the thread of the interface

// Console keyboard. Blocks until it is closed; empty optional when canceled.
std::optional<std::string> AskText(const std::string &header, const std::string &initial, u32 max_length, bool secret = false);

}
