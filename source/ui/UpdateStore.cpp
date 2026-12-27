#include <ui/UpdateStore.hpp>

#include <algorithm>
#include <map>
#include <optional>

#include <app/Version.hpp>

namespace pinx::ui {
namespace {

using pinx::app::IsNewer;
using pinx::app::IsVersion;

std::optional<std::uint64_t> NumberOf(const Entry &e) {
    return pinx::app::PackageNumber(Unescape(e.storage_title.empty() ? e.filename : e.storage_title + " " + e.filename), e.version);
}

// "1.2.0", and not the "196608" of some stores.
bool Readable(const std::string &version) { return IsVersion(version) && version.find('.') != std::string::npos; }

struct Offer { EntryRef item; std::string from, to; };

// A homebrew: the version of the store against the one the app says it has. They are kept
// by different people, and about one in ten never match: what this app installed is
// compared with what the store said then, too.
std::optional<Offer> OfferOf(const Entry &have, const LibraryStore::Origin *origin, const std::vector<EntryRef> &files) {
    // Two items of a store may have the same place on the card. Without knowing which one
    // is there, the older one speaks for the store.
    std::map<std::string, EntryRef> stores;
    for(const auto &f : files) {
        if(f->url.empty() || f->version.empty()) continue;
        auto &best = stores[f->catalog];
        if(origin && best && origin->url == best->url) continue;
        if(!best || (origin && origin->url == f->url) || IsNewer(best->version, f->version)) best = f;
    }
    EntryRef best;
    for(const auto &[catalog, f] : stores) if(!best || IsNewer(f->version, best->version)) best = f;
    if(!best) return std::nullopt;

    const std::string kept = origin ? origin->version : "";
    bool newer = false;
    if(IsVersion(best->version)) {
        const bool a = IsVersion(have.version), b = IsVersion(kept);
        newer = (a || b) && (!a || IsNewer(best->version, have.version)) && (!b || IsNewer(best->version, kept));
    } else {
        // "beta 4" has no order, but the store changed it.
        newer = origin && origin->url == best->url && !kept.empty() && kept != best->version;
    }
    if(!newer) return std::nullopt;
    return Offer{best, IsVersion(kept) && (!IsVersion(have.version) || IsNewer(kept, have.version)) ? kept : have.version, best->version};
}

// A title of the console: by the number it keeps for each package, or else by the version
// that is shown to people.
std::optional<Offer> OfferOf(const Title &title, const LibraryStore::Origin *origin, const std::vector<EntryRef> &files) {
    const Entry &have = *title.entry;
    // Of the eShop, whose games always come in their first version: only the update counts.
    const bool eshop = (have.title_id >> 56) == 1;
    const std::string kept = origin && origin->url.empty() ? "" : origin ? origin->version : "";
    EntryRef by_number, by_text;
    std::uint64_t number = 0;
    for(const auto &f : files) {
        if(f->url.empty() || !f->is_installable) continue;
        if(eshop && f->match_id == have.title_id && f->source != Source::Ports) continue;
        if(const auto n = NumberOf(*f)) {
            if(title.number && *n > *title.number && *n > number) { by_number = f; number = *n; }
            if(title.number && *n != 0) continue;
        }
        if(!Readable(f->version) || !IsVersion(have.version) || !IsNewer(f->version, have.version)) continue;
        if(IsVersion(kept) && !IsNewer(f->version, kept)) continue;
        if(!by_text || IsNewer(f->version, by_text->version)) by_text = f;
    }
    if(by_number) {
        const bool readable = Readable(by_number->version) && IsNewer(by_number->version, have.version);
        return readable ? Offer{by_number, have.version, by_number->version}
                        : Offer{by_number, "v" + std::to_string(*title.number), "v" + std::to_string(number)};
    }
    if(by_text) return Offer{by_text, have.version, by_text->version};
    return std::nullopt;
}

}

void UpdateStore::Tick() {
    bool moved = library_->Revision() != library_at_;
    for(const Source s : kSources) moved |= catalog_->Revision(s) != catalogs_[static_cast<std::size_t>(s)];
    if(moved) Rebuild();
    // The updates of a store may be in a folder nobody opens. Only the games need it, once
    // everything else has arrived.
    if(!scanned_ && !titles_.empty() && !catalog_->Busy()) {
        scanned_ = true;
        const bool games = std::any_of(titles_.begin(), titles_.end(), [](const Title &t) { return !IsHomebrew(*t.entry); });
        if(games && catalog_->HasUnopenedFolders()) catalog_->ScanFolders();
    }
    // What has just been installed leaves before the console is read again.
    const auto gone = [this](const Update &u) {
        const TransferRef t = queue_->Find(u.item->url);
        return t && t->state == Transfer::State::Done && t->entry->version == u.item->version;
    };
    if(std::any_of(all_.begin(), all_.end(), gone)) Filter();
}

void UpdateStore::Rebuild() {
    library_at_ = library_->Revision();
    for(const Source s : kSources) catalogs_[static_cast<std::size_t>(s)] = catalog_->Revision(s);
    titles_ = library_->Titles();
    here_.clear();
    found_.clear();

    std::unordered_map<std::uint64_t, std::size_t> ids;
    std::unordered_map<std::string, std::size_t>   paths, addresses;  // of homebrew
    for(std::size_t i = 0; i < titles_.size(); ++i) {
        const Entry &e = *titles_[i].entry;
        if(!IsHomebrew(e)) { ids.emplace(e.title_id, i); continue; }
        paths.emplace(LibraryStore::KeyOf(e), i);
        if(const auto *o = library_->OriginOf(e); o && !o->url.empty()) {
            addresses.emplace(o->url, i);
            addresses.emplace(o->catalog + "\n" + o->name, i);  // the address may have the version
        }
    }
    std::vector<std::vector<EntryRef>> files(titles_.size());
    const auto at = [](const auto &map, const auto &key) -> std::optional<std::size_t> {
        const auto it = map.find(key);
        return it == map.end() ? std::nullopt : std::optional<std::size_t>(it->second);
    };
    if(!titles_.empty()) for(const Source s : kSources) catalog_->EachFile(s, [&](const EntryRef &e) {
        std::optional<std::size_t> i;
        if(e->match_id) {
            // Whether a DLC is here is not known.
            if(!IsDlc(e->match_id)) i = at(ids, GameOf(e->match_id));
        } else {
            if(!e->binary.empty()) i = at(paths, e->binary);
            if(!i && !addresses.empty() && !(i = at(addresses, e->url))) i = at(addresses, e->catalog + "\n" + e->key);
        }
        if(!i) return;
        if(e->match_id == GameOf(e->match_id)) here_.emplace(e->url, *i);
        files[*i].push_back(e);
    });

    for(std::size_t i = 0; i < titles_.size(); ++i) {
        if(files[i].empty()) continue;
        const Entry &have = *titles_[i].entry;
        const auto *origin = library_->OriginOf(have);
        auto offer = IsHomebrew(have) ? OfferOf(have, origin, files[i]) : OfferOf(titles_[i], origin, files[i]);
        if(!offer) continue;
        auto item = std::make_shared<Entry>(*offer->item);
        if(!IsHomebrew(have)) {
            // The file of a store is often only an ID.
            if(item->storage_title.empty() && item->name != have.name) item->storage_title = item->name;
            item->name = have.name;
            item->key  = have.key;
        }
        if(item->icon_url.empty()) item->icon_url = have.icon_url;
        found_.push_back({titles_[i].entry, std::move(item), offer->from, offer->to, LibraryStore::KeyOf(have), offer->item->version.empty() ? offer->to : offer->item->version});
    }
    std::sort(found_.begin(), found_.end(), [](const Update &a, const Update &b) { return a.title->key < b.title->key; });
    Filter();
}

void UpdateStore::Filter() {
    all_.clear();
    by_key_.clear();
    ignored_ = 0;
    for(const auto &u : found_) {
        const TransferRef t = queue_->Find(u.item->url);
        if(t && t->state == Transfer::State::Done && t->entry->version == u.item->version) continue;
        const auto no = config_->ignored_updates.find(u.key);
        if(no != config_->ignored_updates.end() && no->second == u.version) { ++ignored_; continue; }
        by_key_.emplace(u.key, all_.size());
        all_.push_back(u);
    }
    ++revision_;
}

std::size_t UpdateStore::Left() const {
    return static_cast<std::size_t>(std::count_if(all_.begin(), all_.end(), [this](const Update &u) {
        const TransferRef t = queue_->Find(u.item->url);
        return !t || !t->Pending();
    }));
}

std::uint64_t UpdateStore::LeftBytes() const {
    std::uint64_t n = 0;
    for(const auto &u : all_) {
        const TransferRef t = queue_->Find(u.item->url);
        if(!t || !t->Pending()) n += u.item->size;
    }
    return n;
}

bool UpdateStore::Add(const Update &u) { return queue_->Add(u.item); }

std::size_t UpdateStore::StartAll() {
    std::size_t n = 0;
    for(const auto &u : all_) n += Start(u);
    return n;
}

bool UpdateStore::Ignore(const std::string &key, const std::string &version) {
    config_->ignored_updates[key] = version;
    Filter();
    return config_->Save();
}

bool UpdateStore::ForgetIgnored() {
    config_->ignored_updates.clear();
    Filter();
    return config_->Save();
}

const Title *UpdateStore::Installed(const Entry &item) const {
    auto it = here_.find(item.url);
    for(std::size_t i = 0; it == here_.end() && i < item.options.size(); ++i) it = here_.find(item.options[i]->url);
    return it == here_.end() ? nullptr : &titles_[it->second];
}

const UpdateStore::Update *UpdateStore::For(const Entry &item) const {
    // Something installed: a title has no address, and that of a homebrew is its path.
    std::string key;
    if(item.url.empty() || item.url.starts_with("sdmc:/")) key = LibraryStore::KeyOf(item);
    else if(const Title *t = Installed(item)) key = LibraryStore::KeyOf(*t->entry);
    const auto it = by_key_.find(key);
    return it == by_key_.end() ? nullptr : &all_[it->second];
}

UpdateStore::Here UpdateStore::Of(const Entry &item) const {
    if(For(item)) return Here::Outdated;
    return Installed(item) ? Here::Installed : Here::No;
}

}
