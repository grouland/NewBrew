#pragma once

#include <cstdint>

namespace pinx::app {

// Why a download, an installation or a store failed, for the interface to say in the
// language of the user. The detail, in English, goes beside it. Kept in the queue file
// as a number: new ones go at the end.
enum class Problem : std::uint8_t {
    None, Canceled,
    Network,   // no answer, or the connection dropped
    NoHost,    // the name of the server was not found
    Login,     // the server wants a user and password, or refused them
    Missing,   // the file is not there any more
    Server,    // it answered with an error, or cannot continue a file
    Space,     // no room
    Storage,   // the card or the console did not take what was written
    Damaged,   // not what it should be
    Format,    // not a package this app can read
    Memory,
    System,    // the console refused the content
    Other
};

}
