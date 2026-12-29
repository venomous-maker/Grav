// `grav fmt` — lays out and re-indents Grav source.
//
// The first pass (format_layout.cpp) spaces each line's code and puts the
// statements of a `{ a; b }` block on lines of their own. This one
//   - indents with 4 spaces per open bracket level, where brackets opened on the
//     same line count once (so `spawn(fn() {` indents its body one level);
//   - indents a continuation line (one inside an earlier line's `(` or `[`, or) one
//     extra level after a line ending in a binary
//     operator, `:` or `=>`, and every line of a case body after a bare
//     `case ...:` / `default:` line, up to the next case;
//   - strips trailing whitespace, turns tabs in indentation into spaces, keeps at
//     most one blank line in a row, uses "\n" line ends and ends with a newline.
// Strings (with `${...}`, and `"""` ones line by line), comments and inline C (`%{ ... %}`) are left as they
// are; lines inside multi-line inline C and block comments keep their own text.
#include "driver/format.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace grav {

namespace {

struct Open {
    char ch;
    int lineLevel; // indent level of the line that opened it
    bool header = false; // the `(` of an `if`, `while`, `for`, `switch` or `match`
};

struct Scanner {
    std::vector<Open> stack;
    bool inBlockComment = false;
    bool inCBlock = false;
    bool inTriple = false; // inside a `"""` string, whose lines are its text

    static bool isCloser(char c) { return c == '}' || c == ')' || c == ']'; }

    // Scan one line, updating the bracket stack. `level` is the line's indent.
    // Returns the line's code with strings/comments blanked, for the
    // "ends with an operator" test.
    // Brackets opened on this line remember `openLevel`; a bracket from an earlier
    // line closed mid-line lowers it (`if (a &&\n    b) {` indents its body once).
    std::string scan(const std::string &line, int openLevel) {
        int level = openLevel;
        std::string code;
        code.reserve(line.size());
        size_t i = 0, n = line.size();
        // (a control statement's own `(`: its continuation lines go two levels in,
        // so a wrapped condition does not line up with the body)
        bool header = false;
        {
            size_t s = line.find_first_not_of(" \t");
            if (s != std::string::npos && line.compare(s, 2, "} ") == 0) s = line.find_first_not_of(" \t", s + 1);
            if (s != std::string::npos && line.compare(s, 5, "else ") == 0) s = line.find_first_not_of(" \t", s + 4);
            for (const char *w : {"if", "while", "for", "switch", "match"}) {
                size_t wl = std::strlen(w);
                if (s != std::string::npos && line.compare(s, wl, w) == 0 && s + wl < n &&
                    (line[s + wl] == ' ' || line[s + wl] == '('))
                    header = true;
            }
        }
        while (i < n) {
            char c = line[i];
            if (inBlockComment) {
                if (c == '*' && i + 1 < n && line[i + 1] == '/') { inBlockComment = false; i += 2; }
                else ++i;
                continue;
            }
            if (inTriple) {
                size_t e = line.find("\"\"\"", i);
                if (e == std::string::npos) return code;
                inTriple = false;
                i = e + 3;
                code += "\"\"";
                continue;
            }
            if (inCBlock) {
                if (c == '%' && i + 1 < n && line[i + 1] == '}') { inCBlock = false; i += 2; code += " C "; }
                else ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && line[i + 1] == '/') break;            // line comment
            if (c == '/' && i + 1 < n && line[i + 1] == '*') { inBlockComment = true; i += 2; continue; }
            if (c == '%' && i + 1 < n && line[i + 1] == '{') { inCBlock = true; i += 2; code += " C "; continue; }
            // (by bytes: a compare with a literal per character cost a strlen each)
            if (c == '"' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '"') {
                inTriple = true; i += 3; code += "\"\""; continue;
            }
            if (c == '"') { i = skipString(line, i + 1); code += "\"\""; continue; }
            if (c == '\'') {                                                   // a char literal
                size_t j = i + 1;
                while (j < n && line[j] != '\'') j += line[j] == '\\' ? 2 : 1;
                i = j + 1;
                code += ' ';
                continue;
            }
            if (c == '{' || c == '(' || c == '[') {
                stack.push_back({c, level, header && c == '('});
                header = false;
            }
            else if (isCloser(c) && !stack.empty()) {
                if (stack.back().lineLevel < level) level = stack.back().lineLevel; // closed an earlier line's bracket
                stack.pop_back();
            }
            code += c;
            ++i;
        }
        return code;
    }

    // Past the closing quote of a string starting after `i`'s quote; `${...}`
    // interpolations may contain strings of their own.
    size_t skipString(const std::string &s, size_t i) {
        int interp = 0;
        while (i < s.size()) {
            char c = s[i];
            if (interp == 0) {
                if (c == '\\') { i += 2; continue; }
                if (c == '"') return i + 1;
                if (c == '$' && i + 1 < s.size() && s[i + 1] == '{') { interp = 1; i += 2; continue; }
                ++i;
            } else {
                if (c == '"') { i = skipString(s, i + 1); continue; }
                if (c == '{') ++interp;
                else if (c == '}') --interp;
                ++i;
            }
        }
        return i; // unterminated: the rest of the line
    }
};

bool endsWithContinuation(const std::string &code) {
    // (a view, and the operators as views: no string made per line and operator)
    size_t e = code.find_last_not_of(" \t\r");
    if (e == std::string::npos) return false;
    std::string_view t(code.data(), e + 1);
    static constexpr std::string_view ops[] = {"&&", "||", "??", "=>", "==", "!=", "<=", ">=", "+", "-", "*", "/",
                                               "%", "&", "|", "^", "=", "<", ">", "?", ":"};
    for (std::string_view o : ops) {
        if (t.size() < o.size() || t.compare(t.size() - o.size(), o.size(), o) != 0) continue;
        if (o == "+" && t.size() >= 2 && t[t.size() - 2] == '+') return false; // x++
        if (o == "-" && t.size() >= 2 && t[t.size() - 2] == '-') return false; // x--
        if (o == ">" && t.size() >= 2 && t[t.size() - 2] == '-') return false; // -> (a return type follows)
        if (o == ">" && t.find('<') != std::string_view::npos) return false;        // a generic close: Array<T>
        if (o == "*" && t.size() >= 2 && t[t.size() - 2] == '/') return false; // end of /* */
        if (o == "*" && t.size() >= 2 && t[t.size() - 2] != ' ') return false; // T*, use a.*
        if (o == "&" && t.size() >= 2 && t[t.size() - 2] != ' ' && t[t.size() - 2] != '&') return false;
        if (o == "?" && t.size() >= 2 && t[t.size() - 2] != ' ') return false; // T? (a nullable type), not `c ? a`
        return true;
    }
    return false;
}

} // namespace

// The second pass: every line of laid-out source indented.
constexpr int kMaxIndentLevels = 64;

std::string indentGrav(const std::string &src) {
    std::vector<std::string> lines;
    for (size_t a = 0; a < src.size();) {
        size_t b = src.find('\n', a);
        if (b == std::string::npos) b = src.size();
        lines.emplace_back(src, a, b - a);
        a = b + 1;
    }
    Scanner sc;
    std::string out;
    out.reserve(src.size() + src.size() / 4);
    bool prevBlank = true, continuation = false;
    int chainHead = 0; // the level of the last line not starting with `.`
    // ... per bracket depth: a chain's `.` lines go one level in from the line its
    // chain starts on, not from a line inside one of its calls' arguments
    std::vector<int> heads;
    std::vector<long> cases; // bracket depths of case bodies begun by a bare `case ...:` line (nested switches)
    for (std::string &line : lines) {
        line.erase(line.find_last_not_of(" \t\r") + 1); // (npos + 1 is 0: a blank line empties)
        bool verbatim = sc.inCBlock || sc.inBlockComment || sc.inTriple; // inside multi-line C, a comment or a """ string
        if (verbatim) {
            sc.scan(line, 0);
            out += line;
            out += '\n';
            prevBlank = false;
            continue;
        }
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) {
            if (!prevBlank) out += "\n";
            prevBlank = true;
            continue;
        }
        std::string body = line.substr(first);
        // The level: the innermost open bracket's line + 1, or that bracket's own
        // line level when this line starts by closing it.
        int level = sc.stack.empty() ? 0 : sc.stack.back().lineLevel + (sc.stack.back().header ? 2 : 1);
        size_t k = 0;
        size_t probe = sc.stack.size(); // (the brackets still open after the line's leading closers)
        while (k < body.size() && Scanner::isCloser(body[k]) && probe > 0) {
            level = sc.stack[--probe].lineLevel;
            ++k;
            while (k < body.size() && body[k] == ' ') ++k;
        }
        // A case body's lines sit one level in, until the next case or its switch's `}`.
        bool label = body.compare(0, 5, "case ") == 0 || body.compare(0, 7, "default") == 0;
        while (!cases.empty() && static_cast<long>(probe) < cases.back()) cases.pop_back();
        if (label && !cases.empty() && static_cast<long>(sc.stack.size()) == cases.back()) cases.pop_back();
        bool inCase = !cases.empty() && static_cast<long>(sc.stack.size()) == cases.back();
        if (inCase) { level += 1; continuation = false; }
        // A line that starts with `.` continues a method chain; one that starts with
        // `?`, `:`, `&&`, `||` or `??`, an expression.
        bool chain = (body.size() > 1 && body[0] == '.' && body[1] != '.') ||
                     ((body[0] == '?' || body[0] == ':') && body.compare(0, 2, "::") != 0) ||
                     body.compare(0, 2, "&&") == 0 || body.compare(0, 2, "||") == 0;
        // Inside ( ) or [ ] the bracket already indents continuation lines.
        bool inParens = !sc.stack.empty() && sc.stack.back().ch != '{';
        bool bumped = (continuation || chain) && k == 0 && !inParens;
        if (bumped) level += 1;
        // A chain's `.` line: one level in from the line the chain starts on, also
        // when that line is itself a continuation (an argument on a line of its own).
        bool dot = body.size() > 1 && body[0] == '.' && body[1] != '.';
        size_t depth = sc.stack.size();
        int head = dot && depth < heads.size() && heads[depth] >= 0 ? heads[depth] : chainHead;
        if (dot && k == 0 && head + 1 > level) { level = head + 1; bumped = true; }
        // Brackets opened on a continuation line belong to the statement's level; on
        // a chain's `.` line, to that line's (its arguments go one level further in).
        std::string code = sc.scan(body, bumped && !dot ? level - 1 : level);
        // A continuation line set further in (lined up under an open bracket) stays there.
        // (at most 64 levels: code nested deeper keeps that indent, or 32,000 nested
        // blocks would be written with gigabytes of spaces)
        size_t indent = static_cast<size_t>(std::min(level, kMaxIndentLevels)) * 4;
        if ((inParens || bumped) && k == 0 && first > indent) indent = first;
        out.append(indent, ' ');
        out += body;
        out += '\n';
        if (!dot) {
            chainHead = static_cast<int>(indent / 4);
            heads.resize(depth + 1, -1);
            heads[depth] = chainHead;
        }
        continuation = endsWithContinuation(code);
        size_t last = label ? code.find_last_not_of(" \t\r") : std::string::npos;
        if (label && last != std::string::npos && code[last] == ':') {
            cases.push_back(static_cast<long>(sc.stack.size()));
            continuation = false;
        }
        prevBlank = false;
    }
    while (out.size() >= 2 && out[out.size() - 1] == '\n' && out[out.size() - 2] == '\n') out.pop_back();
    return out;
}

std::string formatGrav(const std::string &source, int width, bool *refused) {
    if (refused) *refused = false;
    // Lines longer than the width: broken one place at a time, re-indented after
    // each round (a continuation line goes one level in), until all fit or none
    // can be broken further. A break made while its line sat further in than it
    // ends up may not be needed: the whole is done again from its own result
    // until that changes nothing (formatting a formatted file changes nothing).
    // (only a wrap can leave such a break: a pass that wrapped nothing is final)
    bool wrappedAny = false;
    auto pass = [&](const std::string &in) {
        wrappedAny = false;
        std::string o = indentGrav(layoutGrav(width > 0 ? reflowGrav(in) : in));
        WrapMemo memo;
        for (int round = 0; width > 0 && round < 16; ++round) {
            bool changed = false, opened = false;
            std::string wrapped = wrapLongLines(o, width, changed, &opened, &memo);
            if (!changed) break;
            wrappedAny = true;
            // (a wrap only adds line breaks: the layout pass is needed again only
            // when it opened out a block, whose `}` then gets a line of its own)
            o = indentGrav(opened ? layoutGrav(wrapped) : wrapped);
        }
        return o;
    };
    std::string out = pass(source);
    // (and one that gave its input back is too: a formatted file costs one pass)
    for (int again = 0; width > 0 && wrappedAny && out != source && again < 3; ++again) {
        std::string next = pass(out);
        if (next == out) break;
        out = next;
    }
    // (the result is lexed again and must hold the same tokens: a change of
    // spacing must never make other tokens, as `- -x` becoming `--x` did)
    if (out != source && !sameTokens(source, out)) {
        if (refused) *refused = true;
        return source;
    }
    return out;
}

namespace {

// The .grav files under `p` (or `p` itself). A symbolic link is never followed:
// in a tree someone else wrote (a clone, an archive), `x.grav` may be a link to
// ~/.bashrc, and formatting it would rewrite that. Links met in a walk are left
// out; one named on the command line is refused (`bad` is set).
void collect(const fs::path &p, std::vector<fs::path> &out, bool &bad) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(p, ec))) {
        if (p != ".") {
            std::cerr << "grav fmt: " << p.string() << " is a symbolic link: give the file it points to\n";
            bad = true;
            return;
        }
    }
    if (fs::is_directory(p, ec)) {
        for (auto it = fs::recursive_directory_iterator(p, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::string name = it->path().filename().string();
            fs::file_status st = it->symlink_status(ec);
            if (fs::is_symlink(st)) continue;                                // (never followed)
            if (fs::is_directory(st) && (name.rfind('.', 0) == 0 || name == "build" || name.rfind("cmake-build", 0) == 0)) {
                it.disable_recursion_pending();
                continue;
            }
            if (fs::is_regular_file(st) && it->path().extension() == ".grav") out.push_back(it->path());
        }
    } else {
        out.push_back(p);
    }
}

// Reads `f` without following a link; false (and a message) unless it is a regular
// file. `st` gets its status (permission bits, owner).
bool readSource(const fs::path &f, std::string &text, struct stat &st) {
    int fd = open(f.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        std::cerr << "grav fmt: cannot read " << f.string()
                  << (fd < 0 && errno == ELOOP ? " (a symbolic link)" : fd >= 0 ? " (not a regular file)" : "") << "\n";
        if (fd >= 0) close(fd);
        return false;
    }
    text.clear();
    char buf[1 << 16];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        text.append(buf, static_cast<size_t>(n));
    }
    close(fd);
    return true;
}

// Writes `text` to a new file beside `f` with `f`'s bits (and owner, where this
// user may give it) and renames it over `f`:
// whatever `f` is by then (a link swapped in, a hard link to another file), only
// the name is replaced, nothing is written through it, and a reader sees the old
// text or the new, never half.
bool writeSource(const fs::path &f, const std::string &text, const struct stat &st) {
    mode_t mode = st.st_mode & 07777;
    std::string tmp = f.string() + ".grav-fmt." + std::to_string(getpid()) + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) return false;
    if (fchown(fd, st.st_uid, st.st_gid) != 0) { /* (only root may give a file away: kept as this user's) */ }
    bool ok = fchmod(fd, mode) == 0;
    for (size_t done = 0; ok && done < text.size();) {
        ssize_t n = write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false; else done += static_cast<size_t>(n);
    }
    if (close(fd) != 0) ok = false;
    if (ok && rename(tmp.c_str(), f.c_str()) == 0) return true;
    unlink(tmp.c_str());
    return false;
}

} // namespace

int runFormat(const std::vector<std::string> &args) {
    bool check = false;
    int width = kFormatWidth;
    std::vector<std::string> targets;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        if (a == "--check") check = true;
        else if ((a == "--width" || a == "-w") && i + 1 < args.size()) width = std::atoi(args[++i].c_str());
        else if (a.rfind("--width=", 0) == 0) width = std::atoi(a.c_str() + 8);
        else if (a == "-h" || a == "--help") {
            std::cerr << "usage: grav fmt [--check] [--width N] [files or directories...]\n"
                         "       grav fmt -          format stdin to stdout\n"
                         "Without arguments, formats the project (or the current directory).\n"
                         "--check lists files that are not formatted and exits 1, changing nothing.\n"
                         "--width N breaks lines longer than N columns (default 100; 0: never).\n";
            return 0;
        } else targets.push_back(a);
    }
    if (targets.size() == 1 && targets[0] == "-") {
        // (read in blocks: through std::cin, synced with stdio, it was a getc per byte)
        std::string in;
        char buf[65536];
        for (;;) {
            ssize_t got = ::read(0, buf, sizeof buf);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) break;
            in.append(buf, static_cast<size_t>(got));
        }
        bool refused = false;
        std::cout << formatGrav(in, width, &refused);
        if (refused) {
            std::cerr << "grav fmt: formatting would have changed more than spacing (a bug in grav fmt, "
                         "please report it): the input is given back unchanged\n";
            return 2;
        }
        return 0;
    }
    if (targets.empty()) targets.push_back(".");
    std::vector<fs::path> files;
    bool bad = false;
    for (const auto &t : targets) collect(t, files, bad);
    int unformatted = 0;
    for (const auto &f : files) {
        std::string before;
        struct stat st{};
        if (!readSource(f, before, st)) return 2;
        bool refused = false;
        std::string after = formatGrav(before, width, &refused);
        if (refused) {
            std::cerr << "grav fmt: " << f.string() << ": formatting would have changed more than spacing "
                         "(a bug in grav fmt, please report it); left as it is\n";
            bad = true;
            continue;
        }
        if (before == after) continue;
        ++unformatted;
        if (check) { std::cout << f.string() << "\n"; continue; }
        if (!writeSource(f, after, st)) { std::cerr << "grav fmt: cannot write " << f.string() << "\n"; return 2; }
        std::cerr << "formatted " << f.string() << "\n";
    }
    if (check && unformatted) std::cerr << "grav fmt: " << unformatted << " file(s) need formatting\n";
    if (bad) return 2;
    return check && unformatted ? 1 : 0;
}

} // namespace grav
