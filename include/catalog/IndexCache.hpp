#pragma once

#include <cstdint>
#include <optional>
#include <string>

// The last index each store sent, on the card: it opens with it and asks the store
// afterwards. Kept as it came (an encrypted one stays encrypted) and compressed, up to a
// total size. May be used from several threads.
namespace pinx::catalog::index_cache {

struct Saved {
    std::string   body;
    std::string   base_url;             // where it came from, after redirects
    std::string   etag, last_modified;  // to ask whether it changed
    std::string   digest;               // of |body|
    std::uint64_t time = 0;             // when the store sent it, in seconds
};

std::string Digest(const std::string &body);

// |user|: a store may show other things to another user. Only a hash of both is kept.
std::optional<Saved> Load(const std::string &url, const std::string &user);
// Apart, so that the index is not twice in the memory while it is read.
std::string Pack(const Saved &index);
void Save(const std::string &url, const std::string &user, const std::string &packed);
// The store sent the same again: it is as new as |time|, and in use.
void Touch(const std::string &url, const std::string &user, std::uint64_t time);
void Remove(const std::string &url, const std::string &user);

// Beside the index, what was made from it: bytes that only who saves them understands.
// They are of use with that same index and |stamp|, which says all else they depend on.
// Not for an encrypted index: what is in it would be open on the card.
struct List {
    Saved       index;  // without the body
    std::string bytes;
};
std::optional<List> LoadList(const std::string &url, const std::string &user, const std::string &stamp);
// |digest|: of the index. After it is saved, which erases the list of the one before.
void SaveList(const std::string &url, const std::string &user, const std::string &stamp, const std::string &digest, std::string bytes);

}
