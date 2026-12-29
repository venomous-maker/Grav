// `grav fmt`: indentation and whitespace normalization for Grav source.
#ifndef GRAV_DRIVER_FORMAT_H
#define GRAV_DRIVER_FORMAT_H

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace grav {

// The width `grav fmt` wraps long lines at, unless told otherwise.
constexpr int kFormatWidth = 100;
// The formatted text. It changes only whitespace, line breaks and `;`s: when the
// result would differ in any other token (a bug), the source is returned as it
// is and `refused` (when given) is set.
std::string formatGrav(const std::string &source, int width = kFormatWidth, bool *refused = nullptr);
// Whether two texts have the same tokens, line breaks and `;`s aside.
bool sameTokens(const std::string &before, const std::string &after);
// One round of wrapping: each line longer than `width` (and not a comment,
// import or inline C) broken once, at its best place; `changed` says whether
// any was, and `opened` whether one of those opened out a block (whose `}` the
// layout then puts on a line of its own). formatGrav re-indents and repeats until
// nothing changes.
// Long lines a round of wrapping found no place in, and how many of each: a
// round that would meet only those again is skipped.
struct WrapMemo {
    struct Hash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
    };
    std::unordered_map<std::string, int, Hash, std::equal_to<>> stuck;
};
std::string wrapLongLines(const std::string &src, int width, bool &changed, bool *opened = nullptr,
                          WrapMemo *memo = nullptr);
// Line breaks that only wrap a statement, taken out so the wrap lays it out afresh.
std::string reflowGrav(const std::string &source);
// The first pass of formatGrav: spacing within lines, a statement per line in blocks.
std::string layoutGrav(const std::string &source);
// `grav fmt [--check] [paths...]`; returns the process exit status.
int runFormat(const std::vector<std::string> &args);

} // namespace grav

#endif // GRAV_DRIVER_FORMAT_H
