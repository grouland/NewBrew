#pragma once

#include <functional>
#include <string>

namespace pinx::download {

// Lowercase hex SHA-256 of a file, streamed in chunks. Empty on error or
// when |on_cancel| answers true.
std::string Sha256File(const std::string &path, const std::function<bool()> &on_cancel = {});

}
