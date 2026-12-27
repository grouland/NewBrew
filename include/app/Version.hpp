#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace pinx::app {

// Whether |offered| comes after |have|, as people write versions: "1.10" after "1.9", "v2.0"
// the same as "2.0.0". The end of it ("-r2", "a") only counts when both have one, because
// an app rarely repeats what its store adds. False when either does not look like a version.
bool IsNewer(const std::string &offered, const std::string &have);
bool IsVersion(const std::string &text);

// The number the console keeps for a package: the "[v65536]" of a file name, or a version
// that is written like that.
std::optional<std::uint64_t> PackageNumber(const std::string &filename, const std::string &version);

}
