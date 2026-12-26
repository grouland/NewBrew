#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pinx::catalog {

// 16 hexadecimal digits; 0 = something else.
std::uint64_t ReadId(std::string_view text);

// A bundled table of text, a title ID and a tab at the start of each line. It is read at
// once and kept as it is, with only where each line begins: whoever asks for a line reads
// it. Turning tens of thousands of them into records took most of the opening of the first
// store. Does not change after it is made: may be asked from several threads.
class IdTable {
    public:
        explicit IdTable(const char *path);
        // What comes after the ID; empty when it is not there. Of a repeated ID, the first.
        std::string_view Find(std::uint64_t id) const;

    private:
        struct Row { std::uint64_t id; std::uint32_t at; };
        std::string      text_;
        std::vector<Row> rows_;  // by ID
};

}
