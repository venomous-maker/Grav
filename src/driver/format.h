// `grav fmt`: indentation and whitespace normalization for Grav source.
#ifndef GRAV_DRIVER_FORMAT_H
#define GRAV_DRIVER_FORMAT_H

#include <string>
#include <vector>

namespace grav {

// The width `grav fmt` wraps long lines at, unless told otherwise.
constexpr int kFormatWidth = 100;
std::string formatGrav(const std::string &source, int width = kFormatWidth);
// One round of wrapping: each line longer than `width` (and not a comment,
// import or inline C) broken once, at its best place; `changed` says whether
// any was. formatGrav re-indents and repeats until nothing changes.
std::string wrapLongLines(const std::string &src, int width, bool &changed);
// The first pass of formatGrav: spacing within lines, a statement per line in blocks.
std::string layoutGrav(const std::string &source);
// `grav fmt [--check] [paths...]`; returns the process exit status.
int runFormat(const std::vector<std::string> &args);

} // namespace grav

#endif // GRAV_DRIVER_FORMAT_H
