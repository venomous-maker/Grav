// gravc — the Grav compiler driver.
//
// Usage:
//   gravc <input.grav> [-o out] [--emit c|bin|both] [-Werror]
//   gravc -            # read source from stdin, write C to stdout
//
// Pipeline: load (with imports) -> lex -> parse -> build symbols ->
//           type-check -> generate C -> optionally compile to a binary.
#include <cstdlib>
#include <filesystem>
#include <map>
#include <cctype>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <algorithm>
#include <chrono>
#include <vector>

#include "common/term_safe.h"
#include "codegen/codegen.h"
#include "codegen/prune.h"
#include "codegen/fold.h"
#include "driver/progress.h"
#include "common/diagnostics.h"
#include "driver/build_cache.h"
#include "driver/infer_cache.h"
#include "driver/lazy_cache.h"
#include "driver/modules.h"
#include "driver/format.h"
#include "driver/packages.h"
#include "driver/self_update.h"
#include "driver/lintfix.h"
#include "common/stack_guard.h"
#include <sys/mman.h>
#include <ucontext.h>
#include <sys/resource.h>
#include "lexer/lexer.h"
#include "lexer/preprocess.h"
#include "parser/parser.h"
#include "sema/enums.h"
#include "sema/entry.h"
#include "sema/monomorph.h"
#include "sema/cells.h"
#include "sema/sanitize.h"
#include "sema/symbols.h"
#include "sema/typechecker.h"
#include "sema/lints.h"

namespace fs = std::filesystem;

namespace {

enum class EmitMode { C, Asm, Bin, Both };

// TinyCC, for --quick: the one install.sh --with-tcc put beside grav, else `tcc` on PATH
// ("" when there is neither).
std::string findTcc() {
    std::error_code ec;
    fs::path beside = grav::currentExecutable().parent_path() / ".." / "share" / "grav" / "tcc" / "bin" / "tcc";
    if (fs::exists(beside, ec) && !ec) return fs::weakly_canonical(beside, ec).string();
    const char *path = std::getenv("PATH");
    std::stringstream dirs(path ? path : "");
    for (std::string d; std::getline(dirs, d, ':');) {
        if (d.empty()) continue;
        fs::path f = fs::path(d) / "tcc";
        if (access(f.c_str(), X_OK) == 0) return f.string();
    }
    return "";
}

std::string readStream(std::istream &in) {
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

using grav::SrcLoc;

// Set while compiling, so diagnostics can suggest where an unknown name lives.
const grav::ModuleLoader *gLoader = nullptr;

// "unknown ... 'Deque'" -> a hint naming the namespace that declares Deque.
std::string unknownNameHint(const std::string &msg) {
    if (!gLoader || msg.find("unknown") == std::string::npos) return "";
    auto q1 = msg.find('\'');
    auto q2 = q1 == std::string::npos ? q1 : msg.find('\'', q1 + 1);
    if (q2 == std::string::npos) return "";
    std::string name = msg.substr(q1 + 1, q2 - q1 - 1);
    name = name.substr(0, name.find('<'));
    if (name.empty() || name.find('.') != std::string::npos) return "";
    auto where = gLoader->whereIs(name);
    if (where.empty()) return "";
    const std::string &ns = where.front();
    return "\n    note: '" + name + "' is declared in " + ns + "; write `use " + ns + "." + name +
           "`, add it to the import list, or call it " + ns + "." + name;
}

// Print a diagnostic, mapping its combined-source line back to the real file:line
// and showing the offending source line with a caret.
// `grav check --json`: diagnostics are collected and printed as one JSON
// document when the driver exits (see JsonReport).
bool gJson = false;
struct JsonDiag {
    std::string file; int line = 0, col = 0; std::string severity, stage, message, note;
    // A lint's fix: replace [line:col, endLine:endCol) with text (1-based; endCol exclusive).
    bool hasFix = false; int fixLine = 0, fixCol = 0, fixEndLine = 0, fixEndCol = 0; std::string fixText;
};
std::vector<JsonDiag> gJsonDiags;
// `grav check --json --types`: the type of every local binding in the checked file.
bool gTypes = false;
struct JsonType { int line = 0, col = 0; std::string name, type; };
std::vector<JsonType> gJsonTypes;

std::string jsonEscape(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\t': o += "\\t"; break;
            case '\r': o += "\\r"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += static_cast<char>(c);
        }
    }
    return o;
}

struct JsonReport {
    ~JsonReport() {
        if (!gJson) return;
        int errors = 0, warnings = 0;
        std::cout << "{\"diagnostics\": [";
        for (size_t i = 0; i < gJsonDiags.size(); ++i) {
            const auto &d = gJsonDiags[i];
            (d.severity == "error" ? errors : warnings)++;
            std::cout << (i ? ",\n  " : "\n  ") << "{\"file\": \"" << jsonEscape(d.file) << "\", \"line\": " << d.line
                      << ", \"column\": " << d.col << ", \"severity\": \"" << d.severity << "\", \"stage\": \""
                      << d.stage << "\", \"message\": \"" << jsonEscape(d.message) << "\""
                      << (d.note.empty() ? "" : ", \"note\": \"" + jsonEscape(d.note) + "\"");
            if (d.hasFix)
                std::cout << ", \"fix\": {\"line\": " << d.fixLine << ", \"column\": " << d.fixCol << ", \"endLine\": "
                          << d.fixEndLine << ", \"endColumn\": " << d.fixEndCol << ", \"text\": \"" << jsonEscape(d.fixText) << "\"}";
            std::cout << "}";
        }
        std::cout << (gJsonDiags.empty() ? "" : "\n") << "], \"errors\": " << errors << ", \"warnings\": " << warnings;
        if (gTypes) {
            std::cout << ", \"types\": [";
            for (size_t i = 0; i < gJsonTypes.size(); ++i) {
                const auto &t = gJsonTypes[i];
                std::cout << (i ? ",\n  " : "\n  ") << "{\"line\": " << t.line << ", \"column\": " << t.col
                          << ", \"name\": \"" << jsonEscape(t.name) << "\", \"type\": \"" << jsonEscape(t.type) << "\"}";
            }
            std::cout << (gJsonTypes.empty() ? "" : "\n") << "]";
        }
        std::cout << "}\n";
    }
};

// The bindings the checker declared in `file` (not in what it imports), with
// readable types. A generic function's body is checked once per instance: a
// binding whose type differs between instances is left out.
void collectTypes(const grav::TypeChecker &checker, const std::vector<SrcLoc> &srcMap, const fs::path &file) {
    std::error_code ec;
    const std::string want = fs::weakly_canonical(file, ec).string();
    std::map<std::string, bool> inFile; // srcMap file -> is the checked file
    std::map<std::tuple<int, int, std::string>, std::string> seen;
    for (const auto &b : checker.bindings()) {
        if (b.line < 1 || b.line > (int)srcMap.size() || b.name.rfind("__", 0) == 0 ||
            b.name.find('$') != std::string::npos || b.type.isError())
            continue;
        const SrcLoc &loc = srcMap[b.line - 1];
        auto it = inFile.find(loc.file);
        if (it == inFile.end()) it = inFile.emplace(loc.file, fs::weakly_canonical(loc.file, ec).string() == want).first;
        if (!it->second) continue;
        std::string type = grav::typeRefName(b.type);
        auto [pos, fresh] = seen.emplace(std::make_tuple(loc.line, b.col, b.name), type);
        if (fresh) gJsonTypes.push_back({loc.line, b.col, b.name, type});
        else if (pos->second != type)
            for (auto &t : gJsonTypes)
                if (t.line == loc.line && t.col == b.col && t.name == b.name) t.type.clear();
    }
    gJsonTypes.erase(std::remove_if(gJsonTypes.begin(), gJsonTypes.end(), [](const JsonType &t) { return t.type.empty(); }),
                     gJsonTypes.end());
}

// A driver-level error ("file:line: message" or plain text).
void reportError(const std::string &msg) {
    if (!gJson) { std::cerr << "gravc: " << msg << "\n"; return; }
    JsonDiag d;
    d.severity = "error";
    d.stage = "import";
    std::string first = msg.substr(0, msg.find('\n'));
    size_t c1 = first.find(':'), c2 = c1 == std::string::npos ? c1 : first.find(':', c1 + 1);
    if (c2 != std::string::npos && c2 > c1 + 1 &&
        first.find_first_not_of("0123456789", c1 + 1) == c2) {
        d.file = first.substr(0, c1);
        d.line = std::stoi(first.substr(c1 + 1, c2 - c1 - 1));
        d.col = 1;
        d.message = msg.substr(c2 + 2);
    } else {
        d.message = msg;
    }
    gJsonDiags.push_back(d);
}

void printDiag(const grav::GravError &d, const std::vector<SrcLoc> &srcMap) {
    std::string label = (d.stage() == "warning") ? "warning" : d.stage() + " error";
    // A lint's suggestion comes after its message (see sema/lints.h).
    std::string message = d.message(), help;
    if (size_t h = message.find(grav::kLintHelp); h != std::string::npos) {
        help = message.substr(h + 1);
        message = message.substr(0, h);
    }
    int combined = d.line();
    SrcLoc loc;
    bool mapped = combined >= 1 && combined <= (int)srcMap.size();
    if (mapped) loc = srcMap[combined - 1];
    if (gJson) {
        JsonDiag j;
        j.file = mapped ? loc.file : "<input>";
        j.line = mapped ? loc.line : combined;
        j.col = d.col();
        j.severity = d.stage() == "warning" ? "warning" : "error";
        j.stage = d.stage();
        j.message = grav::prettyNames(message);
        std::string hint = unknownNameHint(d.message());
        if (!hint.empty()) j.note = hint.substr(hint.find("note: ") + 6);
        if (!help.empty()) j.note = help.substr(help.find("help: ") == 0 ? 6 : 0);
        if (d.hasFix()) {
            const auto &f = d.fix();
            if (f.line >= 1 && f.endLine >= 1 && f.line <= (int)srcMap.size() && f.endLine <= (int)srcMap.size() &&
                srcMap[f.line - 1].file == srcMap[f.endLine - 1].file) {
                j.hasFix = true;
                j.fixLine = srcMap[f.line - 1].line; j.fixCol = f.col;
                j.fixEndLine = srcMap[f.endLine - 1].line; j.fixEndCol = f.endCol;
                j.fixText = f.text;
            }
        }
        gJsonDiags.push_back(j);
        return;
    }
    std::string where = mapped ? (loc.file + ":" + std::to_string(loc.line))
                               : ("line " + std::to_string(combined));
    std::cerr << "gravc: " << where << ":" << d.col() << ": " << label << ": "
              << grav::prettyNames(message) << unknownNameHint(message) << "\n";
    if (mapped) {
        std::ifstream f(loc.file);
        std::string ln;
        for (int i = 0; i < loc.line && std::getline(f, ln); ++i) {}
        if (!ln.empty() || loc.line > 0) {
            std::cerr << "    " << ln << "\n";
            std::cerr << "    " << std::string(std::max(0, d.col() - 1), ' ') << "^\n";
        }
    }
    if (!help.empty()) {
        std::cerr << "    " << help << "\n";
    }
}

// Readable names for generic instances, used to un-mangle diagnostics:
// "HashMap$i64$int" -> "HashMap<long, int>", "fold$string" -> "fold<string>".
void registerDisplayNames(const grav::GenericTables &g) {
    grav::clearDisplayNames();
    auto readable = [](const std::string &name, const std::vector<grav::TypeRef> &args) {
        std::string s = name + "<";
        for (size_t i = 0; i < args.size(); ++i) s += (i ? ", " : "") + grav::typeRefName(args[i]);
        return s + ">";
    };
    // Arguments may themselves be instances, so register in order of length:
    // shorter (inner) names first, which typeRefName then resolves.
    std::vector<std::pair<std::string, const std::pair<std::string, std::vector<grav::TypeRef>> *>> all;
    for (const auto &[inst, origin] : g.instances) all.push_back({inst, &origin});
    for (const auto &[inst, origin] : g.methodInstances) all.push_back({inst, &origin});
    std::sort(all.begin(), all.end(),
              [](const auto &a, const auto &b) { return a.first.size() < b.first.size(); });
    for (const auto &[inst, origin] : all) {
        // Data enum variants read as `Option.Some<int>`, not `Option$Some<int>`.
        std::string name = origin->first;
        if (name.rfind("std.", 0) == 0 && name.find('.', 4) != std::string::npos)
            name = name.substr(name.find('.', 4) + 1); // std.collections.Array -> Array
        std::replace(name.begin(), name.end(), '$', '.');
        grav::setDisplayName(inst, readable(name, origin->second));
    }
}

// Non-generic data enum variants: `Shape$Circle` reads as `Shape.Circle`.
void registerVariantNames(const grav::Program &program) {
    for (const auto &d : program.decls)
        if (auto *c = dynamic_cast<const grav::ClassDecl *>(d.get()); c && c->variantTag >= 0 &&
                                                                    c->typeParams.empty()) {
            std::string shown = c->fqName;
            std::replace(shown.begin(), shown.end(), '$', '.');
            if (shown != c->fqName) grav::setDisplayName(c->fqName, shown);
        }
}

int usage(const char *prog) {
    std::cerr <<
        "usage: " << prog << " <input.grav> [options] [-- args...]\n"
        "       " << prog << " run [file.grav] [-- args]      build and run\n"
        "       " << prog << " build [file.grav]              build a binary\n"
        "       " << prog << " test [file.grav] [--filter text]    run the file's test blocks\n"
        "       " << prog << " bench [file.grav] [--filter text]   time the file's bench blocks (built with -O2)\n"
        "       " << prog << " check [--json] [--types] [file.grav]  type-check only (JSON diagnostics, binding types, for editors)\n"
        "       " << prog << " lint [--fix] [file.grav]       the warnings and lints; --fix applies their fixes to your own files\n"
        "       " << prog << " fmt [--check] [paths]          format source files (fmt - : stdin to stdout)\n"
        "       " << prog << " env [--json]                   where the compiler, standard library and packages are\n"
        "       " << prog << " cache [info] | cache clean [binaries|lto|infer]   the build cache's size; empty it\n"
        "       " << prog << " self-update [--check] [--force] [--ref REF]   update grav (installed by install.sh)\n"
        "       " << prog << " -                              read stdin, write C to stdout\n"
        "       " << prog << " --version                      print the version\n"
        "  inside a project (a grav.toml found upwards), run/build/test/bench without a file use its main\n"
        "\n"
        "packages:\n"
        "  new <name>                     create a project (grav.toml, src/main.grav)\n"
        "  add <source>[@version] [--name n]   add a dependency and install it (a repo, git URL or path)\n"
        "  add <dir> [--name n] [--git]   use a local package as it is (--git clones its commits instead)\n"
        "  install                        install every dependency (exact commits from grav.lock)\n"
        "  update [name]                  move dependencies to their newest tag\n"
        "  remove <name>                  drop a dependency\n"
        "  packages                       list dependencies and where they are installed\n"
        "\n"
        "output:\n"
        "  -o <path>            output path (binary, .c, or .s)\n"
        "  --emit c|asm|bin|both   what to produce (default: c)\n"
        "  -c                   emit C            (alias for --emit c)\n"
        "  -S                   emit assembly     (alias for --emit asm)\n"
        "  -b, --bin            emit a binary     (alias for --emit bin)\n"
        "  -r, --run            build a binary and run it (args after `--`)\n"
        "  --keep-c             keep the generated .c when building a binary\n"
        "\n"
        "codegen (passed to the C compiler):\n"
        "  -O0|-O1|-O2|-O3|-Os|-Ofast|-Og  optimization level (default: -O2; -Og for grav test, -O2 for grav bench, -O0 with -g)\n"
        "  --release            -O3, no stack-trace bookkeeping, NDEBUG\n"
        "  --no-trace           drop call-stack tracing (exceptions report no trace)\n"
        "  --native             tune for this machine (-march=native)\n"
        "  --no-lines           omit #line directives (map generated C to itself)\n"
        "  --race               detect data races between threads (ThreadSanitizer)\n"
        "  --sanitize           detect memory errors and undefined behaviour (ASan+UBSan)\n"
        "  -g | -g0..-g3        include debug info (at that level)\n"
        "  --cc <compiler>      C compiler to use (default: $CC or cc)\n"
        "  --quick              compile the C with TinyCC: a build in about a second, an\n"
        "                       unoptimized binary (also GRAV_QUICK=1; needs install.sh\n"
        "                       --with-tcc or tcc on PATH; falls back to cc)\n"
        "\n"
        "diagnostics:\n"
        "  -Werror              treat warnings as errors\n"
        "  -v, --verbose        print the C compiler command\n"
        "  -h, --help           show this help\n"
        "  --version            print the version\n";
    return 2;
}

// After each function the generated code maps back to the C file itself: turn
// the codegen's reset markers into `#line <next line> "<file.c>"`.
std::string resolveLineResets(const std::string &c, const std::string &cFile) {
    std::string out;
    out.reserve(c.size() + 1024);
    const std::string marker = grav::CodeGen::kLineReset;
    int lineNo = 1;
    size_t pos = 0;
    while (pos < c.size()) {
        size_t eol = c.find('\n', pos);
        if (eol == std::string::npos) eol = c.size();
        std::string ln = c.substr(pos, eol - pos);
        if (ln == marker) {
            std::string esc;
            for (char ch : cFile) { if (ch == '\\' || ch == '"') esc += '\\'; esc += ch; }
            out += "#line " + std::to_string(lineNo + 1) + " \"" + esc + "\"";
        } else {
            out += ln;
        }
        if (eol < c.size()) out += '\n';
        ++lineNo;
        pos = eol + 1;
    }
    return out;
}

std::string stem(const std::string &input) {
    auto dot = input.find_last_of('.');
    return dot == std::string::npos ? input : input.substr(0, dot);
}

} // namespace

// The memory this process holds now, in MB (0 where /proc does not say): for GRAV_TIMES.
// Hands memory the allocator holds free back to the system (glibc keeps freed
// blocks for reuse; a compiler that is done with them should not sit on them
// while the C compiler runs).
static void releaseFreedMemory() {
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
}

static long residentMb() {
    std::ifstream f("/proc/self/status");
    for (std::string line; std::getline(f, line);)
        if (line.rfind("VmRSS:", 0) == 0) return std::atol(line.c_str() + 6) / 1024; // "VmRSS:   1234 kB"
    return 0;
}

static int gravMain(int argc, char **argv) {
    std::string inputPath, outputPath, ccOverride, optFlag, debugFlag;
    bool useStdin = false, toStdout = false, werror = false;
    std::string stdinFor; // --stdin-for FILE
    bool runAfter = false, keepC = false, verbose = false;
    bool trace = true, native = false, release = false, race = false, sanitize = false;
    bool quick = false; // --quick: TinyCC builds the C
    bool lineDirectives = true;
    bool testMode = false;
    bool benchMode = false; // `grav bench`: build optimized, run the bench blocks
    std::string testFilter;
    std::vector<std::string> runArgs;
    EmitMode emit = EmitMode::C;

    // Subcommands: `grav run f.grav`, `grav build f.grav`, `grav test f.grav`.
    int first = 1;
    bool checkOnly = false;
    bool lintMode = false, lintFix = false;   // `grav lint [--fix]`
    JsonReport jsonReport; // prints the --json diagnostics on every exit path
    if (argc > 1 && std::string(argv[1]) == "fmt") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return grav::runFormat(args);
    }
    if (argc > 1 && std::string(argv[1]) == "cache") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return grav::runCacheCommand(args);
    }
    if (argc > 1 && std::string(argv[1]) == "self-update") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return grav::runSelfUpdate(args);
    }
    if (argc > 1 && std::string(argv[1]) == "env") {
        // Where things are, for editors and scripts.
        bool json = argc > 2 && std::string(argv[2]) == "--json";
        fs::path exe = grav::currentExecutable();
        std::string stdDir = grav::stdLibDir().string(), pkgs = grav::packagesDir().string();
        std::string projErr2;
        grav::ProjectConfig pc = grav::findProject(fs::current_path(), projErr2);
        if (json) {
            std::cout << "{\"version\": \"" << GRAV_VERSION << "\", \"compiler\": \"" << jsonEscape(exe.string())
                      << "\", \"std\": \"" << jsonEscape(stdDir) << "\", \"packages\": \"" << jsonEscape(pkgs)
                      << "\", \"project\": \"" << (pc.found ? jsonEscape(pc.root.string()) : "") << "\"}\n";
        } else {
            std::cout << "GRAV_VERSION  " << GRAV_VERSION << "\nGRAV_COMPILER " << exe.string() << "\nGRAV_STD      "
                      << stdDir << "\nGRAV_PACKAGES " << pkgs << "\nproject       "
                      << (pc.found ? pc.root.string() : "(none)") << "\n";
        }
        return 0;
    }
    if (argc > 1 && grav::isPackageCommand(argv[1])) {
        std::vector<std::string> args(argv + 1, argv + argc);
        return grav::runPackageCommand(args);
    }
    if (argc > 1) {
        std::string sub = argv[1];
        if (sub == "run") { runAfter = true; emit = EmitMode::Bin; first = 2; }
        else if (sub == "build") { emit = EmitMode::Bin; first = 2; }
        else if (sub == "test") { testMode = true; runAfter = true; emit = EmitMode::Bin; first = 2; }
        else if (sub == "bench") { testMode = true; benchMode = true; runAfter = true; emit = EmitMode::Bin; first = 2; }
        else if (sub == "check") { checkOnly = true; first = 2; }
        else if (sub == "lint") { checkOnly = true; lintMode = true; first = 2; }
    }

    for (int i = first; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--") {                       // remaining args go to the program
            for (int j = i + 1; j < argc; ++j) runArgs.emplace_back(argv[j]);
            break;
        } else if (arg == "-h" || arg == "--help") {
            usage(argv[0]);
            return 0;
        } else if (arg == "-o") {
            if (i + 1 >= argc) return usage(argv[0]);
            outputPath = argv[++i];
        } else if (arg == "--emit") {
            if (i + 1 >= argc) return usage(argv[0]);
            std::string m = argv[++i];
            if (m == "c") emit = EmitMode::C;
            else if (m == "asm") emit = EmitMode::Asm;
            else if (m == "bin") emit = EmitMode::Bin;
            else if (m == "both") emit = EmitMode::Both;
            else { std::cerr << "gravc: unknown --emit mode '" << m << "'\n"; return usage(argv[0]); }
        } else if (arg == "-c") {
            emit = EmitMode::C;
        } else if (arg == "-S") {
            emit = EmitMode::Asm;
        } else if (arg == "-b" || arg == "--bin") {
            emit = EmitMode::Bin;
        } else if (arg == "-r" || arg == "--run") {
            runAfter = true;
            if (emit == EmitMode::C) emit = EmitMode::Bin;
        } else if (arg == "--keep-c") {
            keepC = true;
        } else if (arg == "--cc") {
            if (i + 1 >= argc) return usage(argv[0]);
            ccOverride = argv[++i];
        } else if (arg == "-O0" || arg == "-O1" || arg == "-O2" || arg == "-O3" ||
                   arg == "-Os" || arg == "-Ofast" || arg == "-Og") {
            optFlag = arg;
        } else if (arg == "-g" || arg == "-g3" || arg == "-g0" || arg == "-g1" || arg == "-g2") {
            debugFlag = arg;
        } else if (arg == "--release") {
            release = true;
            trace = false;
        } else if (arg == "--no-trace") {
            trace = false;
        } else if (arg == "--native") {
            native = true;
        } else if (arg == "--json") {
            gJson = true;
        } else if (arg == "--stdin-for" && i + 1 < argc) {
            // an editor's unsaved buffer for this file, on stdin; its imports from disk
            stdinFor = argv[++i];
            if (inputPath.empty()) inputPath = stdinFor;
        } else if (arg == "--types") {
            gJson = gTypes = true;
        } else if (arg == "--version") {
            std::cout << "grav " << GRAV_VERSION << "\n";
            return 0;
        } else if (arg == "--filter") {
            if (i + 1 >= argc) return usage(argv[0]);
            testFilter = argv[++i];
        } else if (arg == "--no-lines") {
            lineDirectives = false;
        } else if (arg == "--race") {
            race = true;
        } else if (arg == "--quick") {
            quick = true;
        } else if (arg == "--sanitize") {
            sanitize = true;
        } else if (arg == "--fix" && lintMode) {
            lintFix = true;
        } else if (arg == "-Werror") {
            werror = true;
        } else if (arg == "-v" || arg == "--verbose") {
            verbose = true;
        } else if (arg == "-") {
            useStdin = true;
            toStdout = true;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "gravc: unknown option '" << arg << "'\n";
            return usage(argv[0]);
        } else if (inputPath.empty()) {
            inputPath = arg;
        } else {
            return usage(argv[0]);
        }
    }

    // grav.toml (searched upward from the input file, or the current directory)
    // supplies extra import roots and the default file for run/build/test.
    std::string projErr;
    fs::path projStart = inputPath.empty() ? fs::current_path() : fs::path(inputPath).parent_path();
    if (projStart.empty()) projStart = fs::current_path();
    grav::ProjectConfig project = grav::findProject(projStart, projErr);
    if (!projErr.empty()) { reportError(projErr); return 1; }
    if (!useStdin && inputPath.empty() && first == 2 && project.found && !project.main.empty())
        inputPath = project.main.string();
    if (!useStdin && inputPath.empty()) {
        // `grav bench` (etc.) outside a project: say what is missing before the summary.
        if (first == 2)
            std::cerr << "grav " << argv[1] << ": no input file (give one, or run it inside a project with a grav.toml)\n\n";
        return usage(argv[0]);
    }

    // A file of a standard library (an editor checking one in a checkout of Grav, or
    // in another install) is compiled with that library: with another one, each of
    // its types would be declared twice ("duplicate type 'Thread'"). Another file of
    // a checkout (its tests, examples) goes with the checkout's library too, unless
    // GRAV_STD names one.
    if (!useStdin) {
        const char* given = getenv("GRAV_STD");
        if (fs::path tree = grav::stdTreeOf(inputPath, !given || !*given); !tree.empty()) {
            std::error_code tec;
            fs::path cur = grav::stdLibDir();
            if (cur.empty() || !fs::equivalent(cur, tree, tec)) setenv("GRAV_STD", tree.string().c_str(), 1);
        }
    }

    // In a terminal, a long build says what it is doing (see Progress); -v prints the
    // C compiler's command instead.
    grav::Progress progress(isatty(STDERR_FILENO) && !verbose && !toStdout && !checkOnly && !gJson);
    progress.stage("reading " + (useStdin ? std::string("the program") : inputPath) + " and its imports");

    // ---- load source (with imports) ----
    auto loadStart = std::chrono::steady_clock::now();
    std::string source;
    std::vector<SrcLoc> srcMap; // combined line -> original file:line
    if (useStdin) {
        source = readStream(std::cin);
    } else {
        static grav::ModuleLoader loader(project);
        gLoader = &loader;
        if (!stdinFor.empty()) loader.overrideFile(stdinFor, readStream(std::cin));
        std::string err;
        if (!loader.load(inputPath, source, srcMap, err)) {
            reportError(err);
            return 1;
        }
    }

    // After a binary is built (or reused): say so, and run it for `run`/`test`.
    auto finishBuilt = [&](const std::string &exePath, bool tempExe, const std::string &also = "") -> int {
        progress.stop();
        std::string took = progress.elapsed();
        if (!tempExe)
            std::cerr << "gravc: built " << exePath << (also.empty() ? "" : " (and wrote " + also + ")")
                      << (took.empty() ? "" : " in " + took) << "\n";
        if (!runAfter) return 0;
        // A relative path with no directory needs a `./`, or it is looked up on PATH.
        // (No shell: the program's arguments reach it as they are, whatever they hold.)
        std::string runPath = exePath;
        if (runPath.find('/') == std::string::npos) runPath = "./" + runPath;
        std::vector<std::string> argvRun{runPath};
        argvRun.insert(argvRun.end(), runArgs.begin(), runArgs.end());
        if (testMode) setenv("GRAV_TEST_FILTER", testFilter.c_str(), 1);
        int prc = grav::runArgv(argvRun);
        if (tempExe) { std::error_code ec; fs::remove(exePath, ec); }
        // Pass the program's own exit status through.
        if (prc == -1) return 1;
        if (WIFEXITED(prc)) return WEXITSTATUS(prc);
        return 128 + (WIFSIGNALED(prc) ? WTERMSIG(prc) : 0);
    };

    // A program built before from the same source, files, compiler and options:
    // its binary is reused without running the front end or the C compiler.
    std::unique_ptr<grav::BuildCache> whole;
    if (!checkOnly && !toStdout && emit == EmitMode::Bin && !keepC && !gJson) {
        std::vector<std::string> parts{GRAV_VERSION};
        std::error_code sec;
        fs::path self = fs::read_symlink("/proc/self/exe", sec);
        if (!sec) {
            parts.push_back(self.string() + " " + std::to_string(fs::file_size(self, sec)) + " " +
                            std::to_string(fs::last_write_time(self, sec).time_since_epoch().count()));
        }
        // (Where the binary goes is no part of what it is: `-o`'s value is left out.)
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if ((a == "-o" || a == "--output") && i + 1 < argc) { parts.push_back(a); ++i; continue; }
            parts.push_back(a);
        }
        // Every setting that changes the C, or how it is compiled.
        for (const char *v : {"CC", "GRAV_LTO", "GRAV_STD", "GRAV_BIASED", "GRAV_PRUNE", "GRAV_FOLD", "GRAV_QUICK"})
            parts.push_back(std::getenv(v) ? std::getenv(v) : "");
        parts.push_back(source);
        std::string files;
        const std::string *last = nullptr; // (the map has a run of lines per file)
        for (const auto &s : srcMap)
            if (!last || *last != s.file) { files += s.file + "\n"; last = &s.file; }
        parts.push_back(files);
        if (!sec) whole = std::make_unique<grav::BuildCache>(parts);
        std::string exe = outputPath;
        bool tempExe = false;
        if (exe.empty() && testMode) {
            std::error_code tec;
            fs::path tmp = fs::temp_directory_path(tec);
            if (tec) tmp = ".";
            exe = (tmp / ("gravtest-" + std::to_string(getpid()) + "-" + fs::path(stem(inputPath)).filename().string())).string();
            tempExe = true;
        }
        if (exe.empty()) exe = stem(inputPath);
        if (whole && whole->restore(exe)) {
            if (verbose) std::cerr << "gravc: reused the cached build of this program\n";
            return finishBuilt(exe, tempExe);
        }
    }

    if (std::getenv("GRAV_TIMES"))
        std::cerr << "gravc: reading the program and its imports "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - loadStart).count()
                  << " ms (" << source.size() / 1024 << " KB)\n";
    progress.stage("turning " + (useStdin ? std::string("the program") : inputPath) + " into C");
    try {
        // The front end may run more than once: when the checker infers omitted
        // generic type arguments (`maxOf(1, 2)`, `new Box(5)`), it records them and
        // the program is compiled again with them filled in.
        grav::InferenceTable inference;
        std::unique_ptr<grav::Program> programPtr;
        std::unique_ptr<grav::Registry> registryPtr;
        std::unique_ptr<grav::TypeChecker> checkerPtr;
        std::vector<grav::GravError> errors;
        // GRAV_TIMES=1: how long each phase of each pass takes, and the memory held after it (stderr).
        static const bool timesOn = std::getenv("GRAV_TIMES") != nullptr;
        auto clock0 = std::chrono::steady_clock::now();
        auto lap = [&](const char *what, int pass) {
            if (!timesOn) return;
            auto now = std::chrono::steady_clock::now();
            std::cerr << "gravc: " << (pass >= 0 ? "pass " + std::to_string(pass) + " " : std::string()) << what << " "
                      << std::chrono::duration_cast<std::chrono::milliseconds>(now - clock0).count() << " ms, "
                      << residentMb() << " MB held\n";
            clock0 = now;
        };
        // The last build's inferences that still hold seed the first pass (see
        // driver/infer_cache.h): an edit usually needs one pass instead of three.
        std::string seedPath = useStdin || !stdinFor.empty() ? "" : grav::inferCache::pathFor(inputPath, testMode);
        size_t seeded = 0;
        // Library instances' methods the last build used (sema/monomorph.h, LazyPlan):
        // the others are copied as signatures only. GRAV_LAZY=0 copies everything.
        std::string lazyPath = seedPath.empty() ? "" : seedPath + ".lazy";
        if (const char *lz = std::getenv("GRAV_LAZY"); (lz && std::string(lz) == "0") || !gLoader) lazyPath.clear();
        std::vector<char> libraryLine;              // per combined line: std or a package
        unsigned long long libraryHash = 1469598103934665603ULL;
        if (!lazyPath.empty()) {
            std::map<std::string, bool> own;
            libraryLine.resize(srcMap.size());
            size_t at = 0;
            for (size_t i = 0; i < srcMap.size() && at <= source.size(); ++i) {
                size_t eol = source.find('\n', at);
                if (eol == std::string::npos) eol = source.size();
                auto it = own.find(srcMap[i].file);
                if (it == own.end()) it = own.emplace(srcMap[i].file, gLoader->isOwnFile(srcMap[i].file)).first;
                libraryLine[i] = !it->second;
                if (libraryLine[i]) {
                    for (size_t k = at; k < eol; ++k) libraryHash = (libraryHash ^ (unsigned char)source[k]) * 1099511628211ULL;
                    libraryHash = (libraryHash ^ '\n') * 1099511628211ULL;
                }
                at = eol + 1;
            }
        }
        grav::LazyPlan lazyPlan;
        bool lazyOn = false;
        lazyPlan.isLibraryLine = [&libraryLine](int line) {
            return line >= 1 && line <= (int)libraryLine.size() && libraryLine[line - 1];
        };
        for (int attempt = 0;; ++attempt) {
        bool retry = false;
        for (int pass = 0; pass < 8; ++pass) {
            lap("start", pass);
            grav::Lexer lexer(source);
            auto tokens = lexer.tokenize();
            tokens = grav::preprocess(std::move(tokens));
            grav::Parser parser(std::move(tokens));
            programPtr = std::make_unique<grav::Program>(parser.parseProgram());
            if (pass == 0 && attempt == 0) {
                seeded = grav::inferCache::load(seedPath, *programPtr, inference);
                if (timesOn) std::cerr << "gravc: " << seeded << " inference(s) from the last build\n";
                grav::lazyCache::Entry last;
                if (!lazyPath.empty() && grav::lazyCache::load(lazyPath, programPtr->surfaceHash, libraryHash, last)) {
                    lazyPlan.instances = std::move(last.instances);
                    lazyPlan.methods = std::move(last.methods);
                    lazyOn = true;
                }
                if (timesOn) std::cerr << "gravc: " << (lazyOn ? std::to_string(lazyPlan.methods.size()) : std::string("no"))
                                       << " library instance method(s) from the last build\n";
            }
            grav::lowerEnumConstructors(*programPtr); // Shape.Circle(r) -> new Shape$Circle(r)
            {   // fn main() / fn main(args: Array<string>), returning nothing or an int
                auto entryErrors = grav::checkEntryPoint(*programPtr);
                if (!entryErrors.empty()) {
                    for (const auto &err : entryErrors) printDiag(err, srcMap);
                    if (!gJson) std::cerr << "gravc: " << entryErrors.size() << " error(s); aborting\n";
                    return 1;
                }
            }
            grav::boxAssignedCaptures(*programPtr);   // variables lambdas assign live in shared cells
            grav::applyInferences(*programPtr, inference);
            lap("parse", pass);

            // Expand generic structs/functions into concrete instances before symbols.
            errors = grav::monomorphize(*programPtr, &inference, lazyOn ? &lazyPlan : nullptr);
            lap("monomorphize", pass);
            registerDisplayNames(programPtr->generics);
            registerVariantNames(*programPtr);
            // A failed expansion leaves half-made instances; checking them would only
            // bury the real error under follow-on errors from library code.
            if (!errors.empty()) {
                if (seeded > 0 || lazyOn) { retry = true; break; } // (maybe a seed's doing: try without)
                for (const auto &err : errors) printDiag(err, srcMap);
                if (!gJson) std::cerr << "gravc: " << errors.size() << " error(s); aborting\n";
                return 1;
            }
            registryPtr = std::make_unique<grav::Registry>();
            auto buildErrors = registryPtr->build(*programPtr);
            errors.insert(errors.end(), buildErrors.begin(), buildErrors.end());
            lap("registry", pass);

            checkerPtr = std::make_unique<grav::TypeChecker>();
            checkerPtr->setInference(&inference);
            checkerPtr->recordBindings(gTypes);
            inference.added = 0;
            const auto &typeErrors = checkerPtr->check(*programPtr, *registryPtr);
            errors.insert(errors.end(), typeErrors.begin(), typeErrors.end());
            lap("check", pass);
            if (inference.added == 0) break; // nothing new inferred: this pass is final
        }
        // A program that fails with seeds is compiled again without them, so a seed
        // can never be the cause of an error.
        if (!retry && !errors.empty() && (seeded > 0 || lazyOn)) retry = true;
        if (!retry) break;
        if (timesOn) std::cerr << "gravc: errors with the last build's inferences: again without them\n";
        inference = grav::InferenceTable();
        errors.clear();
        seeded = 0;
        lazyOn = false;
        }
        if (errors.empty()) grav::inferCache::save(seedPath, *programPtr, inference);
        grav::Program &program = *programPtr;
        grav::Registry &registry = *registryPtr;
        grav::TypeChecker &checker = *checkerPtr;
        if (gTypes && !useStdin) collectTypes(checker, srcMap, inputPath);

        // Warnings (e.g. unused variables and imports). With -Werror they are fatal.
        std::vector<grav::GravError> warnings = checker.warnings();
        if (gLoader && errors.empty()) {
            // (an import line is in the combined source too: its warning points there)
            std::map<std::string, std::string> canon;
            auto canonical = [&](const std::string &f) -> const std::string & {
                auto it = canon.find(f);
                if (it != canon.end()) return it->second;
                std::error_code ec;
                return canon.emplace(f, fs::weakly_canonical(f, ec).string()).first->second;
            };
            // Lints, on the program's own files, unless `// allow(name)` or `allow(lints)` is on the line.
            std::map<std::string, bool> own;
            std::map<std::pair<std::string, int>, std::string> lines;
            auto sourceLine = [&](const SrcLoc &loc) -> const std::string & {
                auto key = std::make_pair(loc.file, loc.line);
                auto it = lines.find(key);
                if (it != lines.end()) return it->second;
                std::string text, ln;
                gLoader->readText(loc.file, text);
                std::istringstream f(text);
                for (int i = 0; i < loc.line && std::getline(f, ln); ++i) {}
                return lines.emplace(key, ln).first->second;
            };
            std::vector<grav::GravError> lintWarnings = grav::lintProgram(program);
            // Two `use x.*` that both offer a name the code uses: the first one's wins.
            auto declared = [&](const std::string &fq) {
                return registry.declares(fq) || program.generics.ctors.count(fq) || program.generics.functions.count(fq);
            };
            for (const auto &c : grav::globClashes(program.uses, registry.uses(), declared)) {
                if (c.line < 1 || c.line > (int)srcMap.size()) continue;
                const std::string &text = sourceLine(srcMap[c.line - 1]);
                int col = static_cast<int>(text.find_first_not_of(" \t")) + 1;
                auto nsOf = [](const std::string &fq) { return fq.substr(0, fq.rfind('.')); };
                lintWarnings.emplace_back("warning", c.line, col < 1 ? 1 : col,
                    "'" + c.name + "' is in both " + nsOf(c.chosen) + " and " + nsOf(c.other) +
                    ", which are brought in whole; it means " + c.chosen + " [ambiguous-use]" +
                    std::string(1, grav::kLintHelp) + "help: write `use " + c.chosen + "` (or `use " + c.other +
                    "`) to choose, or call it by its full name");
            }
            // Package code that takes another package's names through its import alone.
            {
                std::set<std::string> lookedUp;
                for (const grav::UseTable *t : std::initializer_list<const grav::UseTable *>{&program.uses, &registry.uses()})
                    for (const auto &[key, c] : t->candidates) lookedUp.insert(key.substr(0, key.find('\0')));
                for (const auto &wi : gLoader->wholeImports(lookedUp))
                    for (size_t i = 0; i < srcMap.size(); ++i)
                        if (srcMap[i].line == wi.line && canonical(srcMap[i].file) == wi.file) {
                            grav::GravError w("warning", static_cast<int>(i) + 1, wi.col, wi.message + " [explicit-imports]" +
                                std::string(1, grav::kLintHelp) + "help: write `" + wi.replacement + "`");
                            w.setFix({static_cast<int>(i) + 1, wi.col, static_cast<int>(i) + 1, wi.endCol, wi.replacement});
                            lintWarnings.push_back(std::move(w));
                            break;
                        }
            }
            for (auto &w : lintWarnings) {
                if (w.line() < 1 || w.line() > (int)srcMap.size()) continue;
                const SrcLoc &loc = srcMap[w.line() - 1];
                auto it = own.find(loc.file);
                if (it == own.end()) it = own.emplace(loc.file, gLoader->isOwnFile(loc.file)).first;
                if (!it->second) continue;
                const std::string &m = w.message();
                size_t open = m.rfind(" ["), close = m.find(']', open == std::string::npos ? 0 : open);
                std::string name = open == std::string::npos ? "" : m.substr(open + 2, close - open - 2);
                const std::string &text = sourceLine(loc);
                if (text.find("allow(lints)") != std::string::npos || (!name.empty() && text.find("allow(" + name + ")") != std::string::npos)) continue;
                if (name == "empty-catch") {
                    // (a comment beside it, on its line or the next, says why it is empty)
                    // (the next line counts only when the block does not close on the catch's own)
                    std::string rest = w.col() >= 1 && w.col() <= (int)text.size() ? text.substr(w.col() - 1) : text;
                    size_t open = rest.find('{');
                    bool closed = open != std::string::npos && rest.find('}', open) != std::string::npos;
                    SrcLoc next = loc;
                    next.line += 1;
                    if (rest.find("//") != std::string::npos || (!closed && sourceLine(next).find("//") != std::string::npos)) continue;
                }
                warnings.push_back(w);
            }
            // Classes reflection finds by themselves (ClassInfo.all of a decorated base):
            // importing their file is what puts them in the program.
            std::set<std::string> discoverable;
            {
                std::map<std::string, const grav::ClassDecl *> classes;
                for (const auto &d : program.decls)
                    if (auto *c = dynamic_cast<const grav::ClassDecl *>(d.get())) { classes[c->name] = c; classes[c->fqName] = c; }
                for (const auto &[key, c] : classes) {
                    if (c->isAbstract || key != c->name) continue;
                    const grav::ClassDecl *b = c;
                    for (int hops = 0; hops < 64 && !b->baseName.empty(); ++hops) {
                        auto it = classes.find(b->baseName);
                        if (it == classes.end()) {
                            size_t dot = b->baseName.find_last_of(".:");
                            it = dot == std::string::npos ? classes.end() : classes.find(b->baseName.substr(dot + 1));
                        }
                        if (it == classes.end()) break;
                        b = it->second;
                        if (!b->decorators.empty()) { discoverable.insert(c->name); break; }
                    }
                }
            }
            for (const auto &u : gLoader->unusedImports(discoverable))
                for (size_t i = 0; i < srcMap.size(); ++i)
                    if (srcMap[i].line == u.line && canonical(srcMap[i].file) == u.file) {
                        // `// allow(unused-import)` (or `allow(lints)`) on the import keeps it quiet
                        const std::string text = sourceLine(srcMap[i]);
                        if (text.find("allow(unused-import)") != std::string::npos ||
                            text.find("allow(lints)") != std::string::npos) break;
                        grav::GravError w("warning", static_cast<int>(i) + 1, u.col, u.message);
                        // its fix (for editors' quick fixes): the line, removed
                        if (i + 1 < srcMap.size() && srcMap[i + 1].file == srcMap[i].file && srcMap[i + 1].line == srcMap[i].line + 1)
                            w.setFix({static_cast<int>(i) + 1, 1, static_cast<int>(i) + 2, 1, ""});
                        warnings.push_back(std::move(w));
                        break;
                    }
        }
        // `grav lint --fix`: apply the fixes, then look again (in a fresh run), until
        // none is left; a round that stops the program compiling is undone.
        if (lintMode) {
            const char *roundEnv = std::getenv("GRAV_LINT_ROUND");
            const char *backupEnv = std::getenv("GRAV_LINT_BACKUP");
            int round = roundEnv ? std::atoi(roundEnv) : 0;
            std::string backup = backupEnv ? backupEnv : "";
            if (errors.empty() && lintFix && gLoader) {
                std::vector<grav::LintEdit> edits;
                for (const auto &w : warnings) {
                    if (w.line() < 1 || w.line() > (int)srcMap.size()) continue;
                    const SrcLoc &at = srcMap[w.line() - 1];
                    if (!gLoader->isOwnFile(at.file)) continue;
                    const std::string &m = w.message();
                    size_t open = m.rfind(" ["), close = m.find(']', open == std::string::npos ? 0 : open);
                    std::string name = open == std::string::npos ? "unused-import" : m.substr(open + 2, close - open - 2);
                    grav::LintEdit e;
                    e.file = at.file;
                    e.lint = name;
                    if (w.hasFix()) {
                        const auto &f = w.fix();
                        if (f.line < 1 || f.endLine < 1 || f.line > (int)srcMap.size() || f.endLine > (int)srcMap.size()) continue;
                        const SrcLoc &a = srcMap[f.line - 1], &b = srcMap[f.endLine - 1];
                        if (a.file != b.file || !gLoader->isOwnFile(a.file)) continue;
                        e.file = a.file; e.line = a.line; e.col = f.col; e.endLine = b.line; e.endCol = f.endCol; e.text = f.text;
                    } else if (m.rfind("unused import ", 0) == 0) {
                        e.line = at.line; e.deleteLine = true;
                    } else continue;
                    edits.push_back(e);
                }
                if (!edits.empty() && round < 5) {
                    if (backup.empty()) {
                        // A new folder only this account can enter (mkdtemp: never one that is
                        // there already, so no other account can have put links in it).
                        std::string tmpl = (fs::temp_directory_path() / "grav-lint-XXXXXX").string();
                        if (!mkdtemp(tmpl.data())) {
                            std::cerr << "gravc: cannot make a folder for the backups in " << fs::temp_directory_path().string() << "\n";
                            return 1;
                        }
                        backup = tmpl;
                    }
                    std::vector<std::string> report;
                    int n = grav::applyLintEdits(edits, backup, report);
                    for (const auto &r : report) std::cerr << "fixed " << r << "\n";
                    if (n > 0) {
                        // the next round, in a child: if the fixed files no longer
                        // compile (an error stops it anywhere), this round puts them back
                        std::string next = std::to_string(round + 1);
                        setenv("GRAV_LINT_ROUND", next.c_str(), 1);
                        setenv("GRAV_LINT_BACKUP", backup.c_str(), 1);
                        std::cout.flush();
                        std::cerr.flush();
                        pid_t child = fork();
                        if (child == 0) {
                            execvp(argv[0], argv);
                            _exit(127);
                        }
                        int status = 0;
                        if (child < 0 || waitpid(child, &status, 0) < 0) status = 1 << 8;
                        int code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
                        if (code != 0 && round == 0) {
                            int put = grav::restoreLintBackups(backup);
                            std::cerr << "gravc: the fixes stopped the program compiling; " << put
                                      << " file(s) put back as they were\n";
                        }
                        if (round == 0) fs::remove_all(backup);
                        return code;
                    }
                }
            }
            if (!backup.empty() && round == 0) fs::remove_all(backup);
        }
        for (const auto &w : warnings) printDiag(w, srcMap);

        if (!errors.empty() || (werror && !warnings.empty())) {
            for (const auto &err : errors) printDiag(err, srcMap);
            size_t n = errors.size() + (werror ? warnings.size() : 0);
            if (!gJson) std::cerr << "gravc: " << n << " error(s); aborting\n";
            return 1;
        }
        // `grav check`: the program is valid; stop before generating code.
        if (checkOnly) {
            if (!gJson) std::cerr << "gravc: ok" << (warnings.empty() ? "" : " (" + std::to_string(warnings.size()) + " warning(s))") << "\n";
            return 0;
        }

        // Locals named like C keywords/library functions get C-safe spellings.
        grav::sanitizeIdentifiers(program);

        lap("warnings and lints", -1);
        std::string c;
        bool usesArenas = false;
        std::unordered_set<std::string> stubNames;                    // (see the check after the prune)
        std::unordered_map<std::string, std::string> instanceMethods; // C name -> "Instance.method"
        grav::lazyCache::Entry used;                                  // for the next build's LazyPlan
        used.surface = program.surfaceHash;
        used.library = libraryHash;
        if (!lazyPath.empty()) {
            for (const auto &[inst, how] : program.generics.instances) used.instances.insert(inst);
            used.methods.insert(inference.called.begin(), inference.called.end());
        }
        {
            grav::CodeGen codegen;
            codegen.setTrace(trace);
            codegen.setLineDirectives(lineDirectives);
            codegen.setTestMode(testMode);
            codegen.setBenchMode(benchMode);
            // Hand the line map to codegen so runtime stack traces show real file:line.
            std::vector<grav::SourceMapEntry> cgMap;
            cgMap.reserve(srcMap.size());
            for (const auto &s : srcMap) cgMap.push_back({s.file, s.line});
            c = codegen.generate(program, registry, cgMap);
            usesArenas = codegen.usesArenas();
            stubNames = codegen.stubNames();
            if (!lazyPath.empty()) instanceMethods.insert(codegen.instanceMethods().begin(), codegen.instanceMethods().end());
        }
        lap("C generation", -1);
        // From here on only the C text is needed: let the syntax tree, the checker and
        // the registry go (most of the compiler's memory in a large program), so the
        // passes over the text and the C compiler don't run on top of them.
        checkerPtr.reset();
        registryPtr.reset();
        programPtr.reset();
        releaseFreedMemory();
        lap("freeing the front end", -1);
        // Most methods of generic instances are never called: leave them out of the C
        // (GRAV_PRUNE=0 keeps everything).
        if (const char *pr = std::getenv("GRAV_PRUNE"); !pr || std::string(pr) != "0") c = grav::pruneUnreachable(c);
        // The C must not name a method left out of a library instance. The checker asks
        // for every one a call names, but code the compiler makes by itself may name
        // another: then the build starts over with every method copied (GRAV_LAZY=0).
        // The C's instance methods are what the next build keeps.
        if (!stubNames.empty() || !instanceMethods.empty()) {
            // (names looked up as views of the C: instance methods' have a '$' and "_m_")
            std::unordered_map<std::string_view, const std::string *> named;
            named.reserve(stubNames.size() + instanceMethods.size());
            for (const auto &n : stubNames) named.emplace(n, nullptr);
            for (const auto &[n, key] : instanceMethods) named.emplace(n, &key);
            bool leftOutNamed = false;
            auto ident = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_' || ch == '$'; };
            for (size_t i = c.find("_m_"); i != std::string::npos && !leftOutNamed; ) {
                size_t from = i, to = i + 3;
                while (from > 0 && ident(c[from - 1])) --from;
                while (to < c.size() && ident(c[to])) ++to;
                std::string_view id(c.data() + from, to - from);
                if (id.find('$') != std::string_view::npos)
                    if (auto it = named.find(id); it != named.end()) {
                        if (!it->second) leftOutNamed = true;
                        else used.methods.insert(*it->second);
                    }
                i = c.find("_m_", to);
            }
            if (leftOutNamed) {
                if (timesOn) std::cerr << "gravc: the C names a method left out: building again with every method\n";
                grav::lazyCache::forget(lazyPath);
                progress.stop();
                std::cout.flush();
                std::cerr.flush();
                setenv("GRAV_LAZY", "0", 1);
                execvp(argv[0], argv);
                std::cerr << "gravc: could not start again (" << argv[0] << ")\n";
                return 1;
            }
            if (!lazyPath.empty()) grav::lazyCache::save(lazyPath, used);
        }
        lap("left-out methods", -1);
        // Of what is left, methods of generic instances that compile to the same code
        // are written once (GRAV_FOLD=0 keeps every copy).
        if (const char *fo = std::getenv("GRAV_FOLD"); !fo || std::string(fo) != "0") c = grav::foldGenericInstances(c);

        // Choose the reference-counting scheme (GRAV_BIASED). Biased RC scales across
        // threads but carries a heavier object header, so use it only when the program
        // can actually start a thread; otherwise the lean adaptive scheme (smaller
        // header, faster single-threaded). The only paths that start a thread —
        // async spawns, generators, Thread — all reach pthread_create, whose callers
        // are dropped by the prune above when unreachable, so a reachable
        // "pthread_create(" means the program is genuinely concurrent. Both schemes
        // are correct for any number of threads, so an imprecise guess only affects
        // speed, never correctness. GRAV_BIASED=1 forces biased RC on (e.g. to test
        // it against a single-threaded program).
        bool biasedRc = c.find("pthread_create(") != std::string::npos;
        if (const char *b = std::getenv("GRAV_BIASED"); b && std::string(b) == "1") biasedRc = true;
        c = std::string("#define GRAV_BIASED ") + (biasedRc ? "1" : "0") + "\n" + c;
        // Arena allocation (`arena { }`) costs a check on every `new` and every
        // object free, so it is compiled in only for programs that use it.
        c = std::string("#define GRAV_ARENAS ") + (usesArenas ? "1" : "0") + "\n" + c;

        if (toStdout) {
            std::cout << grav::compactLineDirectives(resolveLineResets(c, "<stdout>"));
            return 0;
        }

        // Decide output paths.
        std::string base = stem(inputPath);
        std::string cPath, exePath = outputPath;
        bool tempC = false; // the .c is an intermediate to delete afterward
        bool tempExe = false; // a `grav test` binary, deleted after it runs
        if (emit == EmitMode::C) {
            cPath = outputPath.empty() ? base + ".c" : outputPath;
        } else if (emit == EmitMode::Both) {
            if (exePath.empty()) exePath = base;
            cPath = base + ".c";
        } else { // Asm or Bin: the .c is intermediate unless --keep-c
            if (exePath.empty() && testMode) {
                std::error_code tec;
                fs::path tmp = fs::temp_directory_path(tec);
                if (tec) tmp = ".";
                exePath = (tmp / ("gravtest-" + std::to_string(getpid()) + "-" +
                                  fs::path(base).filename().string())).string();
                tempExe = true;
            }
            if (exePath.empty()) exePath = (emit == EmitMode::Asm) ? base + ".s" : base;
            if (keepC) {
                cPath = base + ".gen.c";
            } else {
                // A unique scratch file in the temp dir: no clutter next to the
                // sources, and parallel builds cannot collide. (Its #line directives
                // name a fixed file instead: see lineName below.)
                std::error_code tec;
                fs::path tmp = fs::temp_directory_path(tec);
                if (tec) tmp = ".";
                cPath = (tmp / ("gravc-" + std::to_string(getpid()) + "-" +
                                fs::path(base).filename().string() + ".c")).string();
                tempC = true;
            }
        }

        // The C names itself in its #line directives. A scratch file (deleted after the
        // build) is named the same in every build, so the same program gives the same C
        // whatever the output and temporary file are called, and the C compiler's caches
        // match it.
        std::string lineName = tempC ? "grav-generated.c" : cPath;
        c = grav::compactLineDirectives(resolveLineResets(c, lineName));
        lap("line directives", -1);
        std::ofstream out(cPath);
        if (!out) { std::cerr << "gravc: cannot write '" << cPath << "'\n"; return 1; }
        out << c;
        out.close();
        std::string().swap(c); // (the C compiler reads the file)
        releaseFreedMemory();
        lap("writing the C", -1);

        if (emit == EmitMode::C) {
            progress.stop();
            std::cerr << "gravc: wrote " << cPath << "\n";
            return 0;
        }

        // Invoke the system C compiler with any optimization/debug flags.
        const char *ccEnv = std::getenv("CC");
        std::string cc = !ccOverride.empty() ? ccOverride : (ccEnv ? ccEnv : "cc");
        // --quick (or GRAV_QUICK=1): TinyCC compiles the C, unoptimized, in about a second.
        // An explicit compiler (--cc, $CC) wins; if TinyCC is missing, or cannot compile
        // this C (a package's inline C may use what it lacks), cc builds it as usual.
        const char *quickEnv = std::getenv("GRAV_QUICK");
        if (quickEnv && std::string(quickEnv) == "1") quick = true;
        bool viaTcc = false;
        if (quick && ccOverride.empty() && !ccEnv && emit != EmitMode::Asm) {
            if (race || sanitize) {
                std::cerr << "gravc: --quick is ignored with " << (race ? "--race" : "--sanitize")
                          << " (TinyCC has no sanitizers)\n";
            } else {
                std::string tcc = findTcc();
                if (!tcc.empty()) { cc = grav::shellQuote(tcc); viaTcc = true; }
                else std::cerr << "gravc: --quick needs TinyCC (install.sh --with-tcc, or tcc on PATH); building with cc\n";
            }
        }
        // _DEFAULT_SOURCE exposes POSIX (getcwd, popen, usleep, …) under -std=c11.
        // -fwrapv: signed overflow wraps (two's complement) instead of being UB.
        // -fno-strict-aliasing: instances of a generic type that come out the same share one
        // body (codegen/fold.h), so an object is reached through two struct types; GCC may
        // otherwise keep a field in a register over a call that changes it.
        std::string baseFlags = " -std=c11 -D_DEFAULT_SOURCE -fwrapv -fno-strict-aliasing -pipe";
        // Optimize by default; an explicit -O wins, and plain -g means "debug me".
        // `grav test` builds for a quick run: -Og compiles about three times as fast as -O2.
        if (optFlag.empty()) optFlag = release ? "-O3" : !debugFlag.empty() ? "-O0" : benchMode ? "-O2" : testMode ? "-Og" : "-O2";
        baseFlags += " " + optFlag;
        if (release) baseFlags += " -DNDEBUG";
        if (native) baseFlags += " -march=native";
        // Checking builds: instrument the binary (keep frames for readable reports).
        if (race) baseFlags += " -fsanitize=thread -g -fno-omit-frame-pointer";
        // (A null reference is defined in Grav: the program panics, so UBSan's null check would only
        // report what the runtime handles. ASan still reports every other bad access.)
        if (sanitize) baseFlags += " -fsanitize=address,undefined -fno-sanitize=null -g -fno-omit-frame-pointer";
        if (race && sanitize) {
            std::cerr << "gravc: --race and --sanitize cannot be combined\n";
            return 1;
        }
        if (!debugFlag.empty()) baseFlags += " " + debugFlag;
        // Link libm so inline-C `<math.h>` users (e.g. lib/mathf.grav) work; on
        // assembly output there is no link step.
        std::string libs = emit == EmitMode::Asm ? "" : " -lm";
        baseFlags += " -pthread"; // async tasks run on a worker thread pool
        // The flags that depend on the compiler, and the command: (flags, command).
        auto commandFor = [&](const std::string &cc, bool tcc) -> std::pair<std::string, std::string> {
            std::string flags = baseFlags;
            // (TinyCC warns about patterns the generated C uses on purpose, and optimizes nothing.)
            if (tcc) {
                flags += " -w";
                return {flags, cc + flags + " " + grav::shellQuote(cPath) + " -o " + grav::shellQuote(exePath) + libs};
            }
            // A large program is optimized on every core: GCC splits the one C file into
            // partitions at link time (-flto=auto). Most of a big build is optimizing it.
            // GRAV_LTO=1 forces it, GRAV_LTO=0 turns it off.
            const char *ltoEnv = std::getenv("GRAV_LTO");
            std::string ltoWant = ltoEnv ? ltoEnv : "";
            // (--sanitize too: ASan and UBSan instrument each partition, and a large program's
            // checked build would otherwise be one single-threaded compile of all its C.)
            if (emit != EmitMode::Asm && optFlag != "-O0" && !race && ltoWant != "0") {
                std::error_code sz;
                bool large = fs::file_size(cPath, sz) > (16u << 20) && !sz;
                if ((ltoWant == "1" || large) && grav::ccIsGcc(cc)) {
                    flags += " -flto=auto";
                    // Inlined across the program, GCC can't see grav_shdr's range check and
                    // warns that a literal's (absent) string header is written: it never is.
                    flags += " -Wno-stringop-overflow";
                    // GCC 15+ keeps each partition it optimized: after an edit, only the
                    // partitions holding changed code are optimized again.
                    std::string inc = grav::ltoIncrementalDir(cc);
                    // (and at most so many of them: GCC's default, 2048, can reach several GB)
                    if (!inc.empty())
                        flags += " -flto-incremental=\"" + inc + "\" -flto-incremental-cache-size=" +
                                 std::to_string(grav::ltoCacheEntries());
                }
            }
            // With GCC's partition cache, the C goes in on stdin: GCC's cache keys include
            // the input file's name, and on stdin it is always the same.
            bool viaStdin = flags.find("-flto-incremental") != std::string::npos;
            // Clang (macOS's cc) warns about patterns the generated C uses on purpose.
            if (!grav::ccIsGcc(cc)) flags += " -Wno-parentheses-equality -Wno-unused-value";
            std::string cmd = cc + flags + (emit == EmitMode::Asm ? " -S" : "") +
                              (viaStdin ? " -x c -" : " " + grav::shellQuote(cPath)) + " -o " + grav::shellQuote(exePath) + libs +
                              (viaStdin ? " < " + grav::shellQuote(cPath) : "");
            return {flags, cmd};
        };
        auto [flags, cmd] = commandFor(cc, viaTcc);
        // (TinyCC's errors are kept for the note below, not shown: cc builds it then.)
        std::string tccErr = (fs::temp_directory_path() / ("gravc-tcc-" + std::to_string(getpid()) + ".err")).string();
        if (viaTcc) cmd += " 2>" + grav::shellQuote(tccErr);
        if (verbose) std::cerr << "gravc: " << cmd << "\n";
        // The same C built the same way before: its binary is reused.
        grav::BuildCache cache(cPath, cc, flags + libs);
        bool reused = emit != EmitMode::Asm && cache.restore(exePath);
        if (reused && verbose) std::cerr << "gravc: reused the cached build of this program\n";
        if (!reused) progress.stage(viaTcc ? std::string("compiling the C with TinyCC")
                                           : "compiling the C with " + cc + " (a large program takes a few minutes)");
        int rc = reused ? 0 : std::system(cmd.c_str());
        if (viaTcc && rc != 0 && !reused) {
            std::string first;
            std::ifstream err(tccErr);
            for (std::string line; std::getline(err, line);)
                if (auto at = line.find("error:"); at != std::string::npos) { first = line.substr(at); break; }
            progress.stop();
            std::cerr << "gravc: TinyCC could not compile this program" << (first.empty() ? "" : " (" + first + ")")
                      << "; building with cc instead\n";
            cc = ccEnv ? ccEnv : "cc";
            std::tie(flags, cmd) = commandFor(cc, false);
            if (verbose) std::cerr << "gravc: " << cmd << "\n";
            cache = grav::BuildCache(cPath, cc, flags + libs);
            reused = cache.restore(exePath);
            if (!reused) progress.stage("compiling the C with " + cc + " (a large program takes a few minutes)");
            rc = reused ? 0 : std::system(cmd.c_str());
        }
        if (viaTcc) { std::error_code ec; fs::remove(tccErr, ec); }
        progress.stop();
        if (rc == 0 && !reused && emit != EmitMode::Asm) cache.store(exePath);
        if (tempC) { std::error_code ec; fs::remove(cPath, ec); }
        if (rc != 0) {
            std::cerr << "gravc: C compilation failed (" << cc << ")\n";
            return 1;
        }
        if (emit == EmitMode::Asm) {
            std::cerr << "gravc: wrote " << exePath << "\n";
            return 0;
        }
        if (whole && emit == EmitMode::Bin) whole->store(exePath);
        // --run: execute the freshly built binary, forwarding any `-- args`.
        return finishBuilt(exePath, tempExe, emit == EmitMode::Both ? cPath : "");
    } catch (const grav::GravError &e) {
        printDiag(e, srcMap);
        return 1;
    }
}

// gravc runs on a large stack of its own (only what it touches is mapped): the
// parser, the type checker and the code generator recurse once per level of
// nesting, and stop with a diagnostic at grav::kStackBudget, leaving the rest for
// the passes between them (see common/stack_guard.h). The main thread switches to
// it rather than starting a thread: while a process has one thread, malloc takes no
// locks, which keeps every allocation of a compile about an eighth cheaper. Where
// the stack cannot be mapped, gravc runs on the main thread's own.
namespace {
struct MainArgs { int argc; char **argv; int rc; std::size_t stack; };
MainArgs *gMainArgs = nullptr;
ucontext_t gMainContext, gGravContext;
void runGravMain(MainArgs *a) {
    grav::stackGuardInit(a->stack);
    a->rc = gravMain(a->argc, a->argv);
}
void gravEntry() { runGravMain(gMainArgs); }   // (returns to gMainContext: uc_link)
} // namespace

int main(int argc, char **argv) {
    grav::TermSafeBuf::install();      // text from source files and manifests, escaped on stderr
    MainArgs a{argc, argv, 1, grav::kCompilerStack};
    const std::size_t guard = 65536;
    void *mem = mmap(nullptr, guard + grav::kCompilerStack, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (mem != MAP_FAILED && mprotect(mem, guard, PROT_NONE) == 0 && getcontext(&gGravContext) == 0) {
        gMainArgs = &a;
        gGravContext.uc_stack.ss_sp = static_cast<char *>(mem) + guard;
        gGravContext.uc_stack.ss_size = grav::kCompilerStack;
        gGravContext.uc_link = &gMainContext;
        makecontext(&gGravContext, gravEntry, 0);
        if (swapcontext(&gMainContext, &gGravContext) == 0) return a.rc;
    }
    struct rlimit rl {};
    a.stack = getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY ? (std::size_t)rl.rlim_cur : (std::size_t(8) << 20);
    runGravMain(&a);
    return a.rc;
}
