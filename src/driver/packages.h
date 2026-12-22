// The package manager behind `grav new | add | install | update | remove | packages`.
#ifndef GRAV_DRIVER_PACKAGES_H
#define GRAV_DRIVER_PACKAGES_H

#include <string>
#include <vector>

namespace grav {

bool isPackageCommand(const std::string &cmd);
// `args[0]` is the command; returns the process exit status.
int runPackageCommand(const std::vector<std::string> &args);
// `s` as one shell word, whatever it holds: single-quoted, with each `'` escaped.
std::string shellQuote(const std::string &s);
// Runs `argv` (argv[0] found on PATH when it has no slash) with no shell between, and waits:
// returns its wait status, -1 when it could not be started. Like std::system, the caller
// ignores Ctrl-C while it waits, so the child gets it and the caller can clean up after.
int runArgv(const std::vector<std::string> &argv);

} // namespace grav

#endif // GRAV_DRIVER_PACKAGES_H
