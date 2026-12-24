#include <ui/SearchTab.hpp>

#include <algorithm>
#include <cctype>
#include <map>

#include <app/I18n.hpp>

namespace pinx::ui {

using namespace theme;
using pinx::i18n::tr;
using pinx::i18n::trf;

namespace {

// |q| at the start of a word: "acao" finds the genre "Ação", not "Simulação".
bool StartsWord(const std::string &hay, const std::string &q) {
    for(auto at = hay.find(q); at != std::string::npos; at = hay.find(q, at + 1)) {
        const auto before = at ? static_cast<unsigned char>(hay[at - 1]) : ' ';
        if(before < 0x80 && !std::isalnum(before)) return true;
    }
    return false;
}

}

void SearchTab::Tick() {
    const std::uint32_t g = sv_.catalog->Revision(Source::Games), p = sv_.catalog->Revision(Source::Ports);
    if(g == revisions_[0] && p == revisions_[1]) return;
    revisions_[0] = g;
    revisions_[1] = p;

    std::map<std::string, s32> counts;
    for(const Source s : {Source::Games, Source::Ports})
        for(const auto &e : sv_.catalog->AllFiles(s))
            for(const auto &name : e->genres) ++counts[name];
    genres_.clear();
    for(const auto &[name, n] : counts) genres_.push_back({name, n});
    std::stable_sort(genres_.begin(), genres_.end(), [](const GenreCount &a, const GenreCount &b) { return a.count > b.count; });
    if(genres_.size() > kMaxGenres) genres_.resize(kMaxGenres);
    if(mode_ == Mode::Start) focus_ = std::min(focus_, static_cast<s32>(genres_.size()) - 1);
    else Run();
}

void SearchTab::Type() {
    const auto text = AskText(tr("search.placeholder"), mode_ == Mode::Text ? query_ : "", 60);
    if(!text) return;
    if(text->empty()) Clear();
    else Show(Mode::Text, *text);
}

void SearchTab::Show(Mode mode, const std::string &query) {
    mode_  = mode;
    query_ = query;
    for(auto &r : rails_) r.sel = r.first = 0;
    Run();
    focus_ = NextRail(-1, 1);
    sv_.catalog->ScanFolders();
}

void SearchTab::Run() {
    const std::string q = Fold(query_);
    for(s32 i = 0; i < 2; ++i) {
        Rail &r = rails_[i];
        std::vector<std::pair<int, EntryRef>> found;
        for(const auto &e : sv_.catalog->AllFiles(static_cast<Source>(i))) {
            int rank = -1;
            if(mode_ == Mode::Genre) {
                if(std::find(e->genres.begin(), e->genres.end(), query_) != e->genres.end()) rank = 0;
            } else {
                const auto at = e->key.find(q);
                if(at == 0) rank = 0;
                else if(at != std::string::npos) rank = 1;
                else if(StartsWord(e->hay, q)) rank = 2;
            }
            if(rank >= 0) found.push_back({rank, e});
        }
        std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
            return a.first != b.first ? a.first < b.first : a.second->key < b.second->key;
        });
        r.title = tr(i == 0 ? "nav.games" : "nav.ports");
        // Folders keep arriving: the focus stays on the same item.
        const EntryRef old = r.sel > 0 && r.sel < static_cast<s32>(r.items.size()) ? r.items[r.sel] : nullptr;
        r.items.clear();
        for(auto &f : found) r.items.push_back(std::move(f.second));
        if(old) {
            const auto at = std::find_if(r.items.begin(), r.items.end(), [&](const EntryRef &e) { return SameItem(*e, *old); });
            if(at != r.items.end()) r.Move(static_cast<s32>(at - r.items.begin()) - r.sel);
        }
        if(r.sel >= static_cast<s32>(r.items.size())) r.sel = r.first = 0;
    }
    if(focus_ >= 0 && (focus_ > 1 || rails_[focus_].items.empty())) focus_ = NextRail(-1, 1);
}

s32 SearchTab::NextRail(s32 from, s32 d) const {
    for(s32 i = from + d; i >= 0 && i < 2; i += d) if(!rails_[i].items.empty()) return i;
    return d > 0 ? from : -1;
}

void SearchTab::OnButton(u64 k) {
    if((k & key::X) && mode_ != Mode::Start) { Clear(); return; }
    if(k & key::B) {
        if(focus_ >= 0) focus_ = -1;
        else if(mode_ != Mode::Start) Clear();
        else sv_.shell->GoTo(Tab::Discover);
        return;
    }
    if(focus_ < 0) {
        if(k & key::A) Type();
        else if(k & key::Down) {
            if(mode_ != Mode::Start) focus_ = NextRail(-1, 1);
            else if(!genres_.empty()) focus_ = 0;
        }
        return;
    }
    if(mode_ == Mode::Start) {
        const s32 n = static_cast<s32>(genres_.size());
        if(k & key::A) Show(Mode::Genre, std::string(genres_[focus_].name));
        else if((k & key::Left) && focus_ > 0) --focus_;
        else if((k & key::Right) && focus_ < n - 1) ++focus_;
        else if(k & key::Up) focus_ = focus_ < kCols ? -1 : focus_ - kCols;
        else if((k & key::Down) && focus_ / kCols < (n - 1) / kCols) focus_ = std::min(focus_ + kCols, n - 1);
        return;
    }
    Rail &r = rails_[focus_];
    if(k & key::A) sv_.shell->OpenDetails(r.items[r.sel]);
    else if(k & key::Left) r.Move(-1);
    else if(k & key::Right) r.Move(1);
    else if(k & key::Up) focus_ = NextRail(focus_, -1);
    else if(k & key::Down) focus_ = NextRail(focus_, 1);
}

void SearchTab::OnTap(s32 x, s32 y) {
    if(kField.Has(x, y)) {
        focus_ = -1;
        if(mode_ != Mode::Start && x >= 1600) Clear();
        else Type();
        return;
    }
    if(mode_ == Mode::Start) {
        for(s32 i = 0; i < static_cast<s32>(genres_.size()); ++i)
            if(GenreBox(i).Has(x, y)) { Show(Mode::Genre, std::string(genres_[i].name)); return; }
        return;
    }
    if(Nothing()) { if(kMessageButton.Has(x, y)) Type(); return; }
    for(s32 i = 0; i < 2; ++i)
        if(const EntryRef e = rails_[i].Hit(RailY(i), x, y)) { focus_ = i; sv_.shell->OpenDetails(e); return; }
}

void SearchTab::OnDrag(s32 dx, s32) {
    if(mode_ != Mode::Start && dx != 0) rails_[focus_ >= 0 ? focus_ : std::max(0, NextRail(-1, 1))].Scroll(dx);
}

Hints SearchTab::GetHints() const {
    Hints h;
    h.push_back({glyph::A, focus_ < 0 ? tr("hints.type") : tr("hints.open")});
    if(mode_ != Mode::Start) h.push_back({glyph::X, tr("list.clear")});
    h.push_back({glyph::B, tr("hints.back")});
    return h;
}

void SearchTab::Draw(Canvas &c) {
    DrawTile(c, kField, 40, focus_ < 0 && !Nothing());
    c.DrawIcon(Icon::Search, 80, 144, 32, kText2);
    const std::string text = mode_ == Mode::Start ? tr("search.placeholder")
                           : mode_ == Mode::Genre ? trf("search.genre", {query_}) : query_;
    c.TextFit(128, 135, 1440, text, kHead, mode_ == Mode::Start ? kText2 : kText);
    c.TextRight(1840, 142, mode_ == Mode::Start ? std::string(glyph::A) + " " + tr("hints.type")
                                                 : std::string(glyph::X) + " " + tr("list.clear"), kSmall, kText2);

    if(mode_ == Mode::Start) {
        if(genres_.empty()) { c.Text(48, 300, tr("search.start"), kBody, kText2); return; }
        c.Text(48, 232, tr("search.by_genre"), kHead, kText);
        for(s32 i = 0; i < static_cast<s32>(genres_.size()); ++i) {
            const Box b = GenreBox(i);
            DrawTile(c, b, 16, i == focus_);
            c.TextFit(b.x + 24, b.y + 27, 290, genres_[i].name, kBody, kText);
            c.TextRight(b.x + b.w - 24, b.y + 29, std::to_string(genres_[i].count), kSmall, kText2);
        }
        return;
    }
    const std::size_t left = sv_.catalog->ScanLeft();
    const std::string note = left > 0 ? trf("search.scanning", {std::to_string(left)}) : sv_.catalog->HasUnopenedFolders() ? tr("search.folders") : "";
    if(Nothing()) {
        DrawMessage(c, trf(left > 0 ? "search.none_yet" : "search.none_title", {query_}), note, tr("search.again"));
        return;
    }
    for(s32 i = 0; i < 2; ++i) rails_[i].Draw(c, *sv_.covers, RailY(i), focus_ == i, tr("search.none_here"));
    if(!note.empty()) c.Text(48, 960, note, kSmall, kText2);
}

}
