#pragma once

#include <string>

#include <switch.h>

namespace pinx::app {

// Erasing from the card, with the console's own answer. std::filesystem does not do for
// it: remove() takes a file the console refused to erase for one that was not there, and
// remove_all() erases a subfolder while it still holds it open, which the console refuses.
// What is not there counts as erased. They wait a little for what is in use: not for the
// UI thread.
Result EraseFile(const std::string &path);
Result EraseFolder(const std::string &path);  // with everything in it

}
