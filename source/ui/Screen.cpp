#include <ui/Screen.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sys/statvfs.h>

#include <app/Format.hpp>
#include <app/I18n.hpp>
#include <ui/TestInput.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

void DrawButton(Canvas &c, const Box &b, const std::string &label, ButtonStyle style, bool focused, pu::ui::Color gap) {
    if(focused) c.Focus(b.x, b.y, b.w, b.h, 12, gap);
    const auto fill = style == ButtonStyle::Primary ? kText : style == ButtonStyle::Secondary ? kRaised : kSurface;
    const auto text = style == ButtonStyle::Primary ? kOnLight : style == ButtonStyle::Secondary ? kText : kText3;
    c.RoundRect(b.x, b.y, b.w, b.h, 12, fill);
    c.TextCenter(b.x + 12, b.y, b.w - 24, b.h, label, kBody, text);
}

void DrawPill(Canvas &c, const Box &b, const std::string &label, pu::ui::Color fill, pu::ui::Color text, s32 size) {
    c.RoundRect(b.x, b.y, b.w, b.h, b.h / 2, fill);
    c.TextCenter(b.x + 20, b.y, b.w - 40, b.h, label, size, text);
}

void DrawCover(Canvas &c, CoverStore &covers, const Entry &e, const Box &b, s32 radius, pu::ui::Color around,
               CoverStore::Size size) {
    SDL_Texture *tex = covers.Get(e.icon_url, size);
    // While the large one loads, show the thumbnail if there is one.
    if(!tex && size == CoverStore::Size::Large) tex = covers.Get(e.icon_url, CoverStore::Size::Thumb);
    c.RoundRect(b.x, b.y, b.w, b.h, radius, kRaised);
    if(tex) {
        c.Image(tex, b.x, b.y, b.w, b.h, radius, around);
    } else if(e.is_directory) {
        const s32 s = std::min(96, b.w * 2 / 3);
        c.DrawIcon(Icon::Folder, b.x + (b.w - s) / 2, b.y + (b.h - s) / 2, s, kText3);
    } else if(b.w >= 100) {
        std::string f = e.format;
        for(char &ch : f) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        c.TextCenter(b.x, b.y, b.w, b.h, f, kBody, kText3);
    }
}

void DrawMessage(Canvas &c, const std::string &title, const std::string &text, const std::string &button) {
    c.TextCenter(kMargin, 400, kRight - kMargin, 61, title, kTitle, kText);
    const auto lines = c.Wrap(text, kBody, 1100, 2).lines;
    for(std::size_t i = 0; i < lines.size(); ++i)
        c.TextCenter(410, 476 + 41 * static_cast<s32>(i), 1100, 41, lines[i], kBody, kText2);
    if(!button.empty()) DrawButton(c, kMessageButton, button, ButtonStyle::Primary, true, kBg);
}

void Rail::Draw(Canvas &c, CoverStore &covers, s32 y0, bool focused, const std::string &empty_text) const {
    const s32 w = c.TextFit(kMargin, y0, 1400, title, kHead, kText);
    c.Text(kMargin + w + 20, y0 + 9, std::to_string(std::max<std::size_t>(items.size(), total)), kSmall, kText3);
    if(items.empty()) {
        c.Text(kMargin, y0 + kCoverDy, empty_text, kBody, kText2);
        return;
    }
    const s32 n = static_cast<s32>(items.size());
    for(s32 i = first; i < std::min(n, first + kVisible + 1); ++i) {
        const Entry &e = *items[i];
        const s32 x = kMargin + (i - first) * kStep, y = y0 + kCoverDy;
        const bool on = focused && i == sel;
        if(on) c.Focus(x, y, kSize, kSize, 12, kBg);
        DrawCover(c, covers, e, {x, y, kSize, kSize}, 12, kBg);
        if(on) c.TextSlide(x, y0 + kNameDy, kSize, e.name, kSmall, kText);
        else c.TextFit(x, y0 + kNameDy, kSize, e.name, kSmall, kText);
    }
}

bool Rail::Move(s32 d) {
    const s32 to = sel + d;
    if(to < 0 || to >= static_cast<s32>(items.size())) return false;
    sel   = to;
    first = std::clamp(first, sel - kVisible + 1, sel);
    return true;
}

void Rail::Scroll(s32 d) {
    first = std::clamp(first + d, 0, std::max(0, static_cast<s32>(items.size()) - kVisible));
    sel   = std::clamp(sel, first, std::max(first, std::min(first + kVisible, static_cast<s32>(items.size())) - 1));
}

EntryRef Rail::Hit(s32 y0, s32 x, s32 y) {
    if(y < y0 + kCoverDy || y >= y0 + kNameDy + 37 || x < kMargin) return nullptr;
    const s32 col = (x - kMargin) / kStep, i = first + col;
    if((x - kMargin) % kStep >= kSize || i >= static_cast<s32>(items.size())) return nullptr;
    sel   = i;
    first = std::clamp(first, sel - kVisible + 1, sel);
    return items[i];
}

std::string JoinDot(std::initializer_list<std::string> parts) {
    std::string out;
    for(const auto &p : parts) {
        if(p.empty()) continue;
        if(!out.empty()) out += " \xC2\xB7 ";
        out += p;
    }
    return out;
}

std::string KindName(Source s) { return tr(s == Source::Games ? "kind.game" : "kind.port"); }

std::string FormatDate(std::uint64_t d) {
    const unsigned y = static_cast<unsigned>(d / 10000), m = static_cast<unsigned>(d / 100 % 100), day = static_cast<unsigned>(d % 100);
    if(d > 99991231 || y < 1970 || m < 1 || m > 12 || day < 1 || day > 31) return "";
    char ys[16], ms[16], ds[16];
    std::snprintf(ys, sizeof(ys), "%04u", y);
    std::snprintf(ms, sizeof(ms), "%02u", m);
    std::snprintf(ds, sizeof(ds), "%02u", day);
    return trf("format.date", {ys, ms, ds});
}

std::string FormatSpeed(double v) {
    return pinx::app::HumanSize(static_cast<std::uint64_t>(std::max(v, 0.0))) + "/s";
}

std::string FormatTime(double seconds) {
    if(seconds < 0) return "";
    const long s = static_cast<long>(seconds + 0.5);
    if(s < 60) return std::to_string(s) + " s";
    const long m = (s + 30) / 60;
    if(m < 60) return std::to_string(m) + " min";
    return std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min";
}

std::string DestinationName(bool nand) { return tr(nand ? "settings.nand" : "settings.sd_card"); }

SpaceInfo ReadSpace(bool nand) {
    SpaceInfo out;
    if(!nand) {
        struct statvfs st{};
        if(statvfs("sdmc:/", &st) == 0 && st.f_blocks > 0) {
            out.free  = static_cast<std::uint64_t>(st.f_bfree) * st.f_frsize;
            out.total = static_cast<std::uint64_t>(st.f_blocks) * st.f_frsize;
            out.ok    = true;
            return out;
        }
    }
    const NcmStorageId id = nand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
    s64 free = 0, total = 0;
    if(R_SUCCEEDED(nsGetFreeSpaceSize(id, &free)) && R_SUCCEEDED(nsGetTotalSpaceSize(id, &total)) && total > 0 && free >= 0) {
        out.free  = static_cast<std::uint64_t>(free);
        out.total = static_cast<std::uint64_t>(total);
        out.ok    = true;
    }
    return out;
}

std::optional<std::string> AskText(const std::string &header, const std::string &initial, u32 max_length) {
#ifdef PNX_TEST_INPUT
    return TestInput::Get().NextText();
#endif
    SwkbdConfig kb;
    if(R_FAILED(swkbdCreate(&kb, 0))) return std::nullopt;
    swkbdConfigMakePresetDefault(&kb);
    swkbdConfigSetHeaderText(&kb, header.c_str());
    swkbdConfigSetInitialText(&kb, initial.c_str());
    swkbdConfigSetStringLenMax(&kb, max_length);
    std::string out(max_length * 4 + 1, '\0');
    const Result rc = swkbdShow(&kb, out.data(), out.size());
    swkbdClose(&kb);
    if(R_FAILED(rc)) return std::nullopt;
    out.resize(std::char_traits<char>::length(out.c_str()));
    const auto a = out.find_first_not_of(" \t\r\n"), b = out.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : out.substr(a, b - a + 1);
}

}
