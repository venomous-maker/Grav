// Module loading for the driver: resolves `import "..."` lines, finds the
// standard library and the project's grav.toml, and splices modules together.
#ifndef GRAV_DRIVER_MODULES_H
#define GRAV_DRIVER_MODULES_H

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace grav {

// Where a line of the combined source originally came from.
struct SrcLoc {
    std::string file;
    int line = 0;
};

// A third-party package listed under [dependencies] in grav.toml:
//   json5 = "github.com/someone/json5@v1.2.0"
//   http2 = { git = "https://gitlab.com/team/http2", version = "v0.3.1" }
struct Dependency {
    std::string name;    // what imports use: import "json5" / "json5/parser"
    std::string source;  // "github.com/someone/json5", a URL, or a local path
    std::string version; // tag, branch or commit ("" = newest tag, else the default branch)
    // `name = { path = "../json5" }`: used in place from that directory (relative to
    // grav.toml), not cloned: edits show at once, nothing is pinned in grav.lock.
    bool local = false;
};

// grav.lock pins each dependency to the commit that was installed.
struct LockEntry {
    std::string source, version, commit;
};

// grav.toml, found by searching upward from a directory:
//   name = "app"
//   main = "src/main.grav"        # what `grav run` / `grav test` build by default
//   lib = "src/lib.grav"          # a package's entry point for `import "<name>"`
//   paths = ["lib", "vendor"]     # extra import roots (relative to grav.toml)
//   [dependencies]
//   json5 = "github.com/someone/json5@v1.2.0"
//   db = { path = "../grav-db" }   # a package in a local directory, used as it is
struct ProjectConfig {
    bool found = false;
    std::filesystem::path root; // directory holding grav.toml
    std::string name;
    std::filesystem::path main;
    std::filesystem::path lib;
    std::string grav; // `grav = ">=1.7.0"`: the compiler versions it builds with
    std::vector<std::filesystem::path> paths;
    std::vector<Dependency> deps;
    std::vector<std::pair<std::string, LockEntry>> lock; // from grav.lock
    const LockEntry *locked(const std::string &name) const {
        for (const auto &[n, e] : lock) if (n == name) return &e;
        return nullptr;
    }
};

// Whether `version` meets a grav.toml `grav` requirement: comma-separated
// ">=1.7.0", ">1.7", "<2", "<=1.9", "=1.7.2", "^1.7" (same major), "~1.7.2"
// (same minor), or a bare version meaning at least that one.
bool versionSatisfies(const std::string &version, const std::string &requirement);

// Where packages are cloned: $GRAV_PACKAGES, else ~/.local/grav/packages (the home from
// the password database when HOME is unset).
std::filesystem::path packagesDir();
// "github.com/a/b" -> "github.com/a/b"; URLs and paths -> a cache-friendly key.
std::string sourceKey(const std::string &source);
// The installed directory of a dependency at a version or commit.
std::filesystem::path packagePath(const std::string &source, const std::string &versionOrCommit);
// Whether a source key or version can name a cache folder: relative, and no part of it
// empty, ".", "..", starting with "-", or holding a control character or a backslash.
bool safeCacheName(const std::string &s);
// Whether `dir`, and every folder from the cache down to it, belongs to this account
// and is not writable by every account.
bool trustedPackageDir(const std::filesystem::path &dir);
// The commit a git checkout is at, read from its files ("" when it cannot tell).
std::string gitHead(const std::filesystem::path &dir);
// Where `dep` is installed (from grav.lock, else any installed version); empty if not installed.
std::filesystem::path installedPackage(const ProjectConfig &project, const Dependency &dep);
// Parse one dependency value (`"src@ver"` or `{ git = ..., version = ... }`).
Dependency parseDependency(const std::string &name, const std::string &value);

ProjectConfig findProject(const std::filesystem::path &start, std::string &err);

// The standard library directory ($GRAV_STD, $GRAV_HOME/lib, next to the
// executable, or the source tree it was built from); empty if none is found.
std::filesystem::path stdLibDir();
// The standard library tree a file belongs to (the nearest folder above it holding
// std.grav and prelude.grav, or, with `checkouts`, the lib folder of the Grav
// checkout it is in), or "" when it is in none.
std::filesystem::path stdTreeOf(const std::filesystem::path &file, bool checkouts = true);
// This program's own file (empty if the system cannot tell).
std::filesystem::path currentExecutable();

class ModuleLoader {
public:
    explicit ModuleLoader(ProjectConfig project) : project_(std::move(project)) {}

    // Load `path` and, recursively, its imports (each module at most once).
    // Fills `srcMap` so combined line N (1-based) maps to its original file:line.
    bool load(const std::filesystem::path &path, std::string &out, std::vector<SrcLoc> &srcMap,
              std::string &err);
    // Namespaces in which a loaded module declares `name` (for "did you mean" hints).
    std::vector<std::string> whereIs(const std::string &name) const;
    // Imports in the program's own files (not the standard library's or a
    // package's) whose file names nothing the import provides: each as the
    // importing file, its line and column, and a message.
    struct Unused {
        std::string file;
        int line = 0, col = 0;
        std::string message;
    };
    // `discoverable`: classes reflection finds without their name being written
    // (concrete subclasses of a decorated class, e.g. ApogeeModule's): an import
    // providing one is used just by being compiled in.
    std::vector<Unused> unusedImports(const std::set<std::string> &discoverable = {}) const;
    // In a package's library code (the files its grav.toml `lib` reaches), an
    // import that brings another package in whole: `import "grav-db"` adds
    // `use db.*`, so a name that package adds later can change what this code
    // means. Each with the names the file uses from it (only names in
    // `lookedUp`, the ones the compiler resolved) and the import to write
    // instead, `import { A, B } from "grav-db"`, spanning [col, endCol).
    struct WholeImport {
        std::string file;
        int line = 0, col = 0, endCol = 0;
        std::string message, replacement;
    };
    std::vector<WholeImport> wholeImports(const std::set<std::string> &lookedUp) const;
    // Whether `p` is one of the program's own files (not the standard library's
    // or a package's): lints are reported for these only.
    bool isOwnFile(const std::filesystem::path &p) const { return !isLibrary(p) && packageRootOf(p).empty(); }
    // `--stdin-for FILE`: read `p` as `text` (an editor's unsaved buffer)
    // instead of from disk; everything it imports still comes from disk.
    void overrideFile(const std::filesystem::path &p, std::string text);
    // A file's text: the override when there is one, else what is on disk
    // (false when it cannot be read).
    bool readText(const std::filesystem::path &p, std::string &text) const;

private:
    // Resolve an import spec written in `fromDir`; empty path when not found.
    std::filesystem::path resolve(const std::string &spec, const std::filesystem::path &fromDir,
                                  std::vector<std::string> &tried);
    // The project (or package) a directory belongs to, cached.
    const ProjectConfig &projectOf(const std::filesystem::path &dir);
    // One copy of each package for the whole program: the directory chosen for
    // a package name (the program's own declaration, else a local path anywhere
    // in the graph, else the first one found), worked out once.
    const std::map<std::string, std::filesystem::path> &chosenPackages();
    std::map<std::string, std::filesystem::path> chosen_;
    bool chosenReady_ = false;
    std::string packageErr_; // a chosen package this grav cannot build (its `grav` requirement)

    // What the loader learned about each file: the namespaces it opens, the
    // names it declares (name -> namespace), and the files it imports.
    struct ModInfo {
        std::vector<std::string> namespaces;
        std::vector<std::pair<std::string, std::string>> names;
        std::vector<std::string> imports;
        // Each import line as written (for unusedImports()).
        struct ImportLine {
            std::string spec, alias, key;
            std::vector<std::pair<std::string, std::string>> only;
            int line = 0, col = 0;
            bool allowed = false; // `// allow(unused)` after it
        };
        std::vector<ImportLine> importLines;
        std::vector<std::string> macros; // #define names
    };
    bool isLibrary(const std::filesystem::path &p) const; // under the std dir
    // The root of the package (a dependency) holding `p`, or "" (see packageRoots_).
    std::string packageRootOf(const std::filesystem::path &p) const;
    std::vector<std::string> packageRoots_;                // canonical roots of the packages imported so far
    std::vector<std::string> closure(const std::string &key) const;
    // The `use` line an import adds to the importing scope (see load()).
    bool importUses(const std::string &key, const std::string &spec, const std::string &alias,
                    const std::vector<std::pair<std::string, std::string>> &only, std::string &uses,
                    std::string &err) const;

    ProjectConfig project_;
    std::map<std::string, std::string> overrides_; // canonical path -> text (overrideFile)
    std::set<std::string> visited_;
    std::vector<std::pair<std::string, ProjectConfig>> projects_;
    std::map<std::string, ModInfo> info_;
    bool preludeLoaded_ = false;
};

} // namespace grav

#endif // GRAV_DRIVER_MODULES_H
