// `grav fmt`'s first pass: spacing within lines, and blocks laid out one statement
// per line. It works on tokens, so strings, comments and inline C are never
// touched, and it only adds line breaks where a statement already ends:
//   - one space around binary operators, `=`, `->`, `=>` and `??`, after `,` and
//     `:` (and before a ternary's `:`), between a keyword and its `(`, and inside
//     `{ ... }` on one line; none inside `( )` and `[ ]`, around `.`, `..`, `?.`
//     and `::`, after a prefix operator, or before a call's `(`, an index's `[`,
//     `,`, `;` or a postfix `!`, `?`, `++`;
//   - `<` and `>` in type arguments, an operator method's name (`operator[]=`),
//     preprocessor lines, and gaps of two spaces or more (alignment) are kept as
//     they are;
//   - a `{ a; b }` on one line becomes one statement per line (the `;`s dropped
//     where a line break ends the statement as well), and so does a function's,
//     method's, constructor's or destructor's body on one line, `fn f() { a; }`
//     (its `;` kept; an empty `{}` and a lambda's body stay), a `{` followed on its line
//     by code that runs past the line gets a line break after it, and a `}`
//     closing an earlier line's `{` after other code gets one before it.
// The second pass (formatGrav) then indents every line.
#include "driver/format.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace grav {

namespace {

enum class K { Word, Num, Str, Comment, CBlock, Punct, Newline };

// A token's text, or the whitespace before it: a view into the source lexed (or
// into the token list's own store, for whitespace written with tabs), so lexing
// copies no text. Compared with a literal (`text == "("`, thousands of times per
// line), the literal's length is known when compiling: one length check and a
// memcmp, not a strlen and an out-of-line compare.
struct Text : std::string_view {
    Text() = default;
    Text(std::string_view s) : std::string_view(s) {}
    Text(const char *s) : std::string_view(s) {}
    template <size_t N> bool operator==(const char (&lit)[N]) const {
        return size() == N - 1 && std::memcmp(data(), lit, N - 1) == 0;
    }
    template <size_t N> bool operator!=(const char (&lit)[N]) const { return !(*this == lit); }
    bool operator==(std::string_view o) const { return static_cast<std::string_view>(*this) == o; }
    bool operator!=(std::string_view o) const { return !(*this == o); }
};

// A fixed set of words or operators: looked up among those of the same first
// byte (one or two), by length, then compared, with no tree to walk.
class Words {
    std::vector<std::string_view> byFirst[256];
public:
    Words(std::initializer_list<const char *> list) {
        for (const char *w : list) byFirst[static_cast<unsigned char>(w[0])].emplace_back(w);
    }
    size_t count(std::string_view w) const {
        if (w.empty()) return 0;
        for (const auto &x : byFirst[static_cast<unsigned char>(w[0])])
            if (x.size() == w.size() && std::memcmp(x.data(), w.data(), w.size()) == 0) return 1;
        return 0;
    }
};

struct Tok {
    K k;
    Text text;
    Text ws; // the whitespace before it, as written (a tab as four spaces)
};

// The tokens of a source, which must outlive them; whitespace that is not a run
// of spaces in the source (tabs, a `\r`) is kept here. (A deque: its strings stay
// put as it grows, and when the list is moved.)
struct Toks : std::vector<Tok> {
    std::deque<std::string> store;
};

// (a table, not isalpha/isalnum through the C locale for every byte of every name;
// ASCII only, as those are in the "C" locale grav runs in)
struct CharClass {
    bool start[256] = {}, part[256] = {}, digit[256] = {}, multi[256] = {};
    CharClass() {
        for (int c = 'a'; c <= 'z'; ++c) start[c] = part[c] = true;
        for (int c = 'A'; c <= 'Z'; ++c) start[c] = part[c] = true;
        start['_'] = part['_'] = true;
        for (int c = '0'; c <= '9'; ++c) part[c] = digit[c] = true;
        for (char c : std::string_view(".<>:?-=!&|+*/%^")) multi[static_cast<unsigned char>(c)] = true;
    }
};
const CharClass kChars;
bool identStart(char c) { return kChars.start[static_cast<unsigned char>(c)]; }
bool identPart(char c) { return kChars.part[static_cast<unsigned char>(c)]; }
bool isDigit(char c) { return kChars.digit[static_cast<unsigned char>(c)]; }

// Past a string's closing quote, from just after its opening one; `${...}` may
// hold strings of its own.
size_t skipString(const std::string &s, size_t i) {
    int interp = 0;
    while (i < s.size()) {
        char c = s[i];
        if (interp == 0) {
            if (c == '\\') { i += 2; continue; }
            if (c == '"' ) return i + 1;
            if (c == '\n') return i; // unterminated
            if (c == '$' && i + 1 < s.size() && s[i + 1] == '{') { interp = 1; i += 2; continue; }
            ++i;
        } else {
            if (c == '"') { i = skipString(s, i + 1); continue; }
            if (c == '{') ++interp;
            else if (c == '}') --interp;
            ++i;
        }
    }
    return i;
}

Toks lex(const std::string &src) {
    static const char *puncts[] = {"...", "..=", "<<=", ">>=", "..", "::", "?.", "??", "->", "=>", "==", "!=",
                                   "<=", ">=", "&&", "||", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=",
                                   "|=", "^=", "<<", ">>", "**"};
    Toks out;
    out.reserve(src.size() / 4);
    // the whitespace since the last token: [wsFrom, wsTo) of the source when only
    // spaces, else `ws` as it reads (tabs as four spaces, `\r` dropped)
    size_t wsFrom = 0, wsTo = 0;
    bool wsOwn = false;
    std::string ws;
    size_t i = 0, n = src.size();
    const std::string_view all(src);
    auto push = [&](K k, size_t from, size_t to) {
        Text w;
        if (wsOwn) { out.store.push_back(ws); w = Text(std::string_view(out.store.back())); }
        else w = Text(all.substr(wsFrom, wsTo - wsFrom));
        out.push_back({k, Text(all.substr(from, to - from)), w});
        wsOwn = false; wsFrom = wsTo = 0; ws.clear();
    };
    auto space = [&](size_t at, const char *as) {   // one byte of whitespace at `at`
        if (!wsOwn && (wsFrom == wsTo || wsTo == at) && as[0] == ' ' && as[1] == 0) {
            if (wsFrom == wsTo) wsFrom = at;
            wsTo = at + 1;
            return;
        }
        if (!wsOwn) { ws.assign(src, wsFrom, wsTo - wsFrom); wsOwn = true; }
        ws += as;
    };
    while (i < n) {
        char c = src[i];
        if (c == '\n') {
            wsOwn = false; wsFrom = wsTo = 0; ws.clear();
            out.push_back({K::Newline, Text(all.substr(i, 1)), Text()});
            ++i;
            continue;
        }
        if (c == ' ') { space(i, " "); ++i; continue; }
        if (c == '\t') { space(i, "    "); ++i; continue; }
        if (c == '\r') { space(i, ""); ++i; continue; }
        size_t s = i;
        if (c == '#' && (out.empty() || out.back().k == K::Newline)) { // a preprocessor line, as written
            while (i < n && (src[i] != '\n' || src[i - 1] == '\\')) ++i;
            push(K::CBlock, s, i);
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') ++i;
            push(K::Comment, s, i);
        } else if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            size_t e = src.find("*/", i + 2);
            i = e == std::string::npos ? n : e + 2;
            push(K::Comment, s, i);
        } else if (c == '%' && i + 1 < n && src[i + 1] == '{') {
            size_t e = src.find("%}", i + 2);
            i = e == std::string::npos ? n : e + 2;
            push(K::CBlock, s, i);
        } else if ((c == '"' && i + 2 < n && src[i + 1] == '"' && src[i + 2] == '"') ||
                   (c == 'r' && i + 3 < n && src[i + 1] == '"' && src[i + 2] == '"' && src[i + 3] == '"')) {
            size_t q = src[i] == 'r' ? i + 1 : i;
            size_t e = src.find("\"\"\"", q + 3);
            i = e == std::string::npos ? n : e + 3;
            push(K::Str, s, i);
        } else if (c == 'r' && i + 1 < n && src[i + 1] == '"' && (i == 0 || !identPart(src[i - 1]))) {
            size_t e = src.find('"', i + 2);
            i = e == std::string::npos ? n : e + 1;
            push(K::Str, s, i);
        } else if (c == '"') {
            i = skipString(src, i + 1);
            push(K::Str, s, i);
        } else if (c == '\'') {
            ++i;
            while (i < n && src[i] != '\'' && src[i] != '\n') i += src[i] == '\\' ? 2 : 1;
            if (i < n && src[i] == '\'') ++i;
            push(K::Str, s, i);
        } else if (isDigit(c)) {
            bool hex = c == '0' && i + 1 < n && (src[i + 1] == 'x' || src[i + 1] == 'X');
            while (i < n) {
                char d = src[i];
                if (identPart(d)) ++i;
                else if (d == '.' && i + 1 < n && isDigit(src[i + 1])) ++i;
                else if ((d == '+' || d == '-') && !hex && (src[i - 1] == 'e' || src[i - 1] == 'E')) ++i;
                else break;
            }
            push(K::Num, s, i);
        } else if (identStart(c)) {
            while (i < n && identPart(src[i])) ++i;
            push(K::Word, s, i);
        } else {
            size_t len = 1;
            // (only these bytes start an operator of two or three)
            if (kChars.multi[static_cast<unsigned char>(c)])
            for (const char *p : puncts) {              // (compared in place: no string per try)
                size_t pl = p[1] == 0 ? 1 : p[2] == 0 ? 2 : 3;
                if (p[0] == c && i + pl <= n && std::memcmp(src.data() + i, p, pl) == 0) { len = pl; break; }
            }
            i += len;
            push(K::Punct, s, i);
        }
    }
    return out;
}

template <size_t N> bool is(const Tok *t, const char (&text)[N]) { return t && t->k == K::Punct && t->text == text; }
template <size_t N> bool isWord(const Tok *t, const char (&text)[N]) { return t && t->k == K::Word && t->text == text; }

// Keywords after which an operator is a prefix one and `(` is not a call.
const Words &controlWords() {
    static const Words s = {"return", "case", "in", "yield", "throw", "else", "step", "if",
                                            "while", "for", "do", "switch", "match", "await", "let", "const",
                                            "is", "as", "catch", "default", "and", "or", "not", "defer"};
    return s;
}

// Keywords a `{` after which is a value (a map literal or a destructuring pattern).
const Words &literalAfter() {
    static const Words s = {"return", "yield", "in", "case", "let", "const", "throw", "await"};
    return s;
}

// Does `t` end an operand (so a following `-` is binary, `(` a call, `++` postfix)?
bool endsOperand(const Tok *t) {
    if (!t) return false;
    switch (t->k) {
    case K::Word: return !controlWords().count(t->text);
    case K::Num: case K::Str: return true;
    case K::Punct: return t->text == ")" || t->text == "]";
    default: return false;
    }
}

const Words &binaryOps() {
    static const Words s = {"=", "==", "!=", "<=", ">=", "&&", "||", "+=", "-=", "*=", "/=",
                                            "%=", "&=", "|=", "^=", "<<=", ">>=", "??", "**", "+", "-", "*",
                                            "/", "%", "|", "&", "^", "<<", "->", "=>"};
    return s;
}

// Roles that depend on the neighbours, worked out once per token.
enum class Role { Plain, Prefix, Postfix, Binary, Nullable, Ternary, TernaryColon, PointerType, Keep,
                  Literal, // the braces of a map literal, `{"a": 1}`, whose inside keeps its spacing
                  Name };  // a keyword used as a member or function name: `g.step()`, `fn match()`

// The `>` (or `>>`) closing a type argument list opened by the `<` at i, if what
// lies between looks like types; npos otherwise.
size_t genericClose(const std::vector<Tok> &t, size_t i) {
    int depth = 0;
    // (no type argument list is 2,000 tokens long: past that it is comparisons, and
    // the scan from every `<` of `a<a<a<...` would cost the square of the line)
    size_t stop = std::min(t.size(), i + 2000);
    for (size_t k = i; k < stop; ++k) {
        const Tok &x = t[k];
        if (x.k == K::Word || x.k == K::Num) continue;
        if (x.k != K::Punct) return std::string::npos;
        const Text &s = x.text;
        if (s == "<") ++depth;
        else if (s == ">") --depth;
        else if (s == ">>") depth -= 2;
        else if (s != "," && s != "." && s != "*" && s != "[" && s != "]" && s != "(" && s != ")" &&
                 s != "->" && s != "?" && s != ":")
            return std::string::npos;
        if (depth == 0) return k;
        if (depth < 0) return std::string::npos;
    }
    return std::string::npos;
}

// Is the `<` at i a type argument list's (rather than a comparison)?
bool opensGeneric(const std::vector<Tok> &t, size_t i) {
    static const Words decl = {"fn", "class", "struct", "interface", "trait", "enum", "type",
                                               "typedef"};
    if (i == 0) return false;
    const Tok &p = t[i - 1];
    if (p.k == K::Punct) return p.text == "::";
    if (p.k != K::Word) return false;
    if (std::isupper(static_cast<unsigned char>(p.text[0]))) return true; // Array<int>, T<...>
    size_t k = i - 1; // `fn name<T>`, `fn Point.name<T>`, `fn Array<T>.name<T, K>`
    while (k >= 2 && t[k - 1].k == K::Punct && t[k - 1].text == ".") {
        if (t[k - 2].k == K::Word) { k -= 2; continue; }
        if (t[k - 2].k != K::Punct || (t[k - 2].text != ">" && t[k - 2].text != ">>")) break;
        // (a receiver's type arguments: back to their `<`, a few tokens at most)
        size_t q = k - 2;
        int depth = 0;
        for (size_t n = 0; n < 64; ++n) {
            if (t[q].k == K::Punct && t[q].text == ">") ++depth;
            else if (t[q].k == K::Punct && t[q].text == ">>") depth += 2;
            else if (t[q].k == K::Punct && t[q].text == "<" && --depth == 0) break;
            if (q == 0) break;
            --q;
        }
        if (depth != 0 || q == 0 || t[q - 1].k != K::Word) break;
        k = q - 1;
    }
    return k >= 1 && t[k - 1].k == K::Word && decl.count(t[k - 1].text);
}

std::vector<Role> roles(const std::vector<Tok> &t) {
    std::vector<Role> r(t.size(), Role::Plain);
    std::vector<int> ternaries(1, 0); // open `?`s per bracket depth
    auto prevOf = [&](size_t i) -> const Tok * {
        return i > 0 && t[i - 1].k != K::Newline && t[i - 1].k != K::Comment ? &t[i - 1] : nullptr;
    };
    auto nextOf = [&](size_t i) -> const Tok * { return i + 1 < t.size() ? &t[i + 1] : nullptr; };
    for (size_t i = 0; i < t.size(); ++i) {
        const Tok *p = prevOf(i), *nx = nextOf(i);
        if (t[i].k == K::Word) {
            if ((is(p, ".") || is(p, "?.") || isWord(p, "fn")) && controlWords().count(t[i].text)) r[i] = Role::Name;
            if (t[i].text == "operator") // `operator[]=(`, `operator<(`: the operator stays as written
                for (size_t k = i + 1; k < t.size() && t[k].k == K::Punct && t[k].text != "("; ++k) r[k] = Role::Keep;
            continue;
        }
        if (t[i].k != K::Punct) continue;
        const Text &x = t[i].text;
        if (!p && x == "{") {                // first on its line: a value when the last line ended in `(`, `,`, `[`
            size_t q = i;
            while (q > 0 && (t[q - 1].k == K::Newline || t[q - 1].k == K::Comment)) --q;
            if (q > 0 && (is(&t[q - 1], "(") || is(&t[q - 1], ",") || is(&t[q - 1], "["))) {
                r[i] = Role::Literal;
                ternaries.push_back(0);
                continue;
            }
        }
        if (!p && (x == "-" || x == "+" || x == "*" || x == "&")) { // first on its line: maybe the last line's operand's
            r[i] = Role::Keep;
            continue;
        }
        bool operand = endsOperand(p) || (p && i > 0 && (r[i - 1] == Role::Postfix || r[i - 1] == Role::Nullable ||
                                                         r[i - 1] == Role::Name));
        if (x == "(" || x == "[" || x == "{") ternaries.push_back(0);
        else if ((x == ")" || x == "]" || x == "}") && ternaries.size() > 1) ternaries.pop_back();
        if (r[i] == Role::Keep) {
            // the end of a type argument list
        } else if (x == "<") {
            size_t close = opensGeneric(t, i) ? genericClose(t, i) : std::string::npos;
            if (close != std::string::npos) { // the list's own `<`/`>`s too
                for (size_t k = i; k <= close; ++k)
                    if (t[k].k == K::Punct && (t[k].text == "<" || t[k].text == ">" || t[k].text == ">>"))
                        r[k] = Role::Keep;
            } else {
                r[i] = operand && genericClose(t, i) == std::string::npos ? Role::Binary : Role::Keep;
            }
        } else if (x == ">" || x == ">>") {
            r[i] = operand ? Role::Binary : Role::Keep;
        } else if (x == "->") {
            r[i] = is(p, ")") ? Role::Binary : Role::Keep; // a return type, or `p->m`
        } else if (x == "{" && p && ((p->k == K::Punct && !endsOperand(p) && !is(p, ">") && !is(p, "?") &&
                                      r[i - 1] != Role::Postfix && r[i - 1] != Role::Nullable) ||
                                     (p->k == K::Word && literalAfter().count(p->text)))) {
            r[i] = Role::Literal; // after `=`, `(`, `,`, `:`, `return`, ...: a value
        } else if (x == "!") {
            r[i] = operand && t[i].ws.empty() ? Role::Postfix : Role::Prefix;
        } else if (x == "~") {
            r[i] = Role::Prefix;
        } else if (x == "++" || x == "--") {
            r[i] = operand && t[i].ws.empty() ? Role::Postfix : Role::Prefix;
        } else if (x == "?") {
            bool closes = !nx || nx->k == K::Newline ||
                          (nx->k == K::Punct && std::string(")],=>{;?|}").find(nx->text) != std::string::npos &&
                           nx->text.size() == 1);
            if (operand && t[i].ws.empty() && (closes || nx->k == K::Word)) r[i] = Role::Nullable; // `int?  next: T`
            else { r[i] = Role::Ternary; ++ternaries.back(); }
        } else if (x == ":") {
            if (ternaries.back() > 0) { r[i] = Role::TernaryColon; --ternaries.back(); }
        } else if ((x == "*" || x == "&") && operand &&
                   (!nx || nx->k == K::Newline ||
                    (nx->k == K::Punct && (nx->text == ")" || nx->text == "," || nx->text == "=" ||
                                           nx->text == ">" || nx->text == "]" || nx->text == ";" ||
                                           nx->text == "{" || nx->text == "*" || nx->text == ":" ||
                                           nx->text == "?")))) {
            r[i] = Role::PointerType; // `int*`, `p: Node*`
        } else if (x == "-" || x == "+" || x == "*" || x == "&") {
            r[i] = operand ? Role::Binary : Role::Prefix;
        } else if (binaryOps().count(x)) {
            r[i] = Role::Binary;
        }
    }
    return r;
}

// The whitespace between a and b (both on one line): "", " ", or a's original.
std::string_view gapRule(const Tok &a, Role ra, const Tok &b, Role rb) {
    const std::string_view orig = b.ws;
    auto P = [](const Tok &t, const auto &s) { return is(&t, s); };
    if (b.k == K::Comment) return orig.empty() ? std::string_view(" ") : orig;
    if ((ra == Role::Literal && P(a, "{")) || (rb == Role::Literal && P(b, "}"))) return orig.empty() ? "" : " ";
    if (P(b, "{") && P(a, ">")) return " "; // `class Box<T> {`
    if (ra == Role::Keep || rb == Role::Keep) return orig.empty() ? "" : " ";
    if (a.k == K::CBlock || b.k == K::CBlock) return orig.empty() ? "" : " ";
    // What follows decides first.
    if (P(b, ",") || P(b, ";") || P(b, ")") || P(b, "]")) return P(a, "{") ? " " : "";
    if (rb == Role::Postfix || rb == Role::Nullable || rb == Role::PointerType) return "";
    if (P(b, ".") || P(b, "?.") || P(b, "..") || P(b, "..=") || P(b, "::")) return "";
    if (P(a, ".") || P(a, "?.") || P(a, "..") || P(a, "..=") || P(a, "::") || P(a, "...") || P(a, "@")) return "";
    if (ra == Role::Prefix) return "";
    if (P(a, "(") || P(a, "[")) return "";
    if (rb == Role::Binary || rb == Role::Ternary || rb == Role::TernaryColon) return " ";
    if (ra == Role::Binary || ra == Role::Ternary || ra == Role::TernaryColon) return " ";
    if (P(b, ":")) return "";
    if (P(a, ":") || P(a, ",") || P(a, ";")) return " ";
    if (P(b, "(")) {
        if (a.k == K::Word) return controlWords().count(a.text) && ra != Role::Name ? " " : "";
        if (P(a, ")") || P(a, "]") || ra == Role::Postfix) return "";
        if (P(a, "{") || P(a, "}")) return " ";
        return orig.empty() ? "" : " ";
    }
    if (P(b, "[")) {
        if (a.k == K::Word) return controlWords().count(a.text) && ra != Role::Name ? " " : "";
        if (a.k == K::Str || P(a, ")") || P(a, "]") || ra == Role::Postfix) return "";
        return orig.empty() ? "" : " ";
    }
    if (P(b, "{")) return P(a, "(") || P(a, "[") ? "" : " ";
    if (P(a, "{")) return P(b, "}") ? (orig.empty() ? "" : " ") : " ";
    if (P(b, "}")) return " ";
    if (P(a, "}") || P(a, ")") || P(a, "]")) return " ";
    if (rb == Role::Prefix) return " ";
    if (a.k != K::Punct && b.k != K::Punct) return " ";
    return orig.empty() ? "" : " ";
}

// Whether `a` and `b` written with nothing between would read as other tokens:
// `-` `-` as `--` (a negation becoming a decrement), `+` `+`, `/` `/` (a comment),
// `<` `=`, a word and a word, a number and a `.`. Only pairs whose touching
// characters could join are lexed again, so the cost is small.
bool wouldJoin(const Tok &a, const Tok &b) {
    if (a.text.empty() || b.text.empty()) return false;
    if (a.k == K::Comment || a.k == K::Newline || b.k == K::Newline) return false;
    char x = a.text.back(), y = b.text.front();
    static const std::string ops = "+-*/%<>=!&|^.?:~@#";
    bool joinable = (ops.find(x) != std::string::npos && ops.find(y) != std::string::npos) ||
                    (identPart(x) && identPart(y)) || (a.k == K::Num && (y == '.' || identPart(y))) ||
                    (identPart(x) && (y == '"' || y == '\''));    // (`r` then a string: a raw string)
    if (!joinable) return false;
    std::string both(a.text);                 // (kept: the tokens are views into it)
    both += b.text;
    Toks two = lex(both);
    return two.size() != 2 || two[0].text != a.text || two[1].text != b.text;
}

// The spacing between two tokens: by the rules above, but never none where that
// would make other tokens of them.
// (a view: a literal, or the source's own whitespace)
std::string_view gap(const Tok &a, Role ra, const Tok &b, Role rb) {
    std::string_view g = gapRule(a, ra, b, rb);
    return g.empty() && wouldJoin(a, b) ? std::string_view(" ") : g;
}

// Indexes of each bracket's partner (or npos).
std::vector<size_t> partners(const std::vector<Tok> &t) {
    std::vector<size_t> m(t.size(), std::string::npos), st;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].k != K::Punct) continue;
        const Text &x = t[i].text;
        if (x == "(" || x == "[" || x == "{") st.push_back(i);
        else if ((x == ")" || x == "]" || x == "}") && !st.empty()) {
            m[i] = st.back();
            m[st.back()] = i;
            st.pop_back();
        }
    }
    return m;
}

bool spansLines(const Tok &t) { return t.text.find('\n') != std::string::npos; }

// Is the `{` at o the body of a declared function (`fn name(...) -> T {`, a method,
// `fn Type.name`, `fn operator==`, `constructor(...)`, `destructor()`), not a lambda's
// (`fn(...) {`) or a statement's? Between the parameters' `)` and the `{` only a
// return type may come (which may itself hold a function type's parentheses).
bool declBody(const std::vector<Tok> &t, const std::vector<Role> &r, const std::vector<size_t> &m, size_t o) {
    static const Words between = {"->", "<", ">", ">>", ",", "?", "[", "]", "*", ".", "::"};
    size_t k = o;
    while (k-- > 0) {
        const Tok &x = t[k];
        if (x.k == K::Word) continue;                                // a return type's names
        if (x.k != K::Punct) return false;
        if (x.text != ")") {
            if (between.count(x.text) || r[k] == Role::Keep) continue;
            return false;
        }
        size_t p = m[k];
        if (p == std::string::npos || p == 0) return false;
        size_t q = p - 1;
        if (isWord(&t[q], "fn")) { k = q; continue; }                // a function type in the return type
        if (isWord(&t[q], "constructor") || isWord(&t[q], "destructor")) return true;
        if (t[q].k == K::Punct && (t[q].text == ">" || t[q].text == ">>")) { // `name<T>(`
            int depth = 0;
            for (;; --q) {
                if (t[q].k == K::Punct && t[q].text == ">") ++depth;
                else if (t[q].k == K::Punct && t[q].text == ">>") depth += 2;
                else if (t[q].k == K::Punct && t[q].text == "<") --depth;
                if (depth == 0 || q == 0) break;
            }
            if (q == 0) return false;
            --q;
        }
        if (t[q].k == K::Punct && r[q] == Role::Keep) {              // `fn operator[]=(`
            while (q > 0 && t[q].k == K::Punct && r[q] == Role::Keep) --q;
            if (!isWord(&t[q], "operator")) return false;
        }
        if (t[q].k != K::Word || q == 0) return false;
        size_t f = q - 1;
        while (f >= 2 && is(&t[f], ".") && t[f - 1].k == K::Word) f -= 2;  // `fn Point.name(`
        return isWord(&t[f], "fn");
    }
    return false;
}

// One line too long for `width`: where to break it (the indexes of the tokens a
// break goes after; empty for none). The places, best first:
//   - after a `;` between statements written on one line;
//   - after the `{` of a block written on the line (its `}` then gets a line);
//   - at the outermost bracket depth that has any place:
//       outside brackets, the loosest operator there is: a `?:` (before its `?`
//       and its `:`, both), then `??`, `||`, `&&`, `|`, `^`, `==`/`!=`/`<=`/`>=`,
//       `+`/`-`, `/`/`%` (after the operator);
//       else a call chain, before each `.` of its second and later calls, all of
//       them (`new Mpesa(k).setA(1).setB(2)` puts `.setA(1)` and `.setB(2)` on
//       lines of their own);
//       inside brackets, after a `,`; else an operator, then a chain, as above;
//   - after an opening bracket when nothing inside fits, unless its first part is
//     too long to fit on the next line either (a long string): breaking there
//     would only move the problem one line down.
// For one break, the last place that keeps the first part within the width wins
// (when none does, the first place).
std::vector<size_t> wrapPoints(const std::vector<Tok> &t, const std::vector<Role> &r, size_t from, size_t to,
                               int width, bool inBracket, bool &block) {
    // kind: 0 operator (`prec` its level), 1 comma, 2 bracket, 3 statement, 4 chain,
    // 5 ternary, 6 a map literal opened out (an entry per line); `close`: the column a bracket's closing one ends at (past the line:
    // not closed on it); `first`: the width of a bracket's first part
    struct Place { size_t at; int depth; int end; int kind; int prec = 0; int close = 1 << 30; int first = 0; };
    std::vector<Place> places;
    std::vector<char> open;
    std::vector<long> openPlace; // per open bracket: its place (-1: none)
    std::vector<int> col(to - from + 1, 0); // the column each token ends at
    int c = 0;
    for (size_t i = from; i < to; ++i) { c += static_cast<int>(t[i].ws.size() + t[i].text.size()); col[i - from] = c; }
    auto endAt = [&](size_t i) { return col[i - from]; };
    auto startAt = [&](size_t i) { return endAt(i) - static_cast<int>(t[i].text.size()); };
    const int indent = static_cast<int>(t[from].ws.size());
    size_t genericEnd = 0; // inside type arguments `<...>` up to here: no place
    // (a `,` outside this line's brackets but before a bracket it closes is inside an
    // earlier line's: a place, like any comma in brackets)
    size_t lastUnmatched = from;
    {
        int d = 0;
        for (size_t i = from; i < to; ++i) {
            if (t[i].k != K::Punct) continue;
            const Text &x = t[i].text;
            if (x == "(" || x == "[" || x == "{") ++d;
            else if (x == ")" || x == "]" || x == "}") { if (d > 0) --d; else lastUnmatched = i; }
        }
    }
    // (a `{ a; b }` block is no map: which braces hold a `;` at their own depth,
    // found in one pass, not a scan from each of `{{{...}}}`)
    // (and which hold a `,` or `:` there: entries to put on lines; `{{}}` has none)
    std::vector<char> semiInside(to - from, 0), entries(to - from, 0);
    {
        std::vector<size_t> st;
        for (size_t k = from; k < to; ++k) {
            if (t[k].k != K::Punct) continue;
            const Text &y = t[k].text;
            if (y == "(" || y == "[" || y == "{") st.push_back(k);
            else if (y == ")" || y == "]" || y == "}") { if (!st.empty()) st.pop_back(); }
            else if (y == ";" && !st.empty()) semiInside[st.back() - from] = 1;
            else if ((y == "," || y == ":") && !st.empty()) entries[st.back() - from] = 1;
        }
    }
    for (size_t i = from; i < to; ++i) {
        if (t[i].k != K::Punct) continue;
        if (i < genericEnd) continue;
        if (t[i].text == "<" && opensGeneric(t, i)) {
            size_t close = genericClose(t, i);
            if (close != std::string::npos) { genericEnd = close + 1; continue; }
        }
        const Text &x = t[i].text;
        int depth = static_cast<int>(open.size());
        bool inBlock = !open.empty() && open.back() == '{';
        int col = endAt(i);
        // (a statement goes on past a trailing operator, so each binary one is a place,
        // by its precedence; not `<`, `>`, `<<`, `>>`, which type arguments share, nor
        // `*` and `&`, which at a line's end read as a pointer type, `int*`)
        static const std::vector<std::pair<std::string, int>> levels = {
            {"??", 2}, {"||", 3}, {"&&", 4}, {"|", 5}, {"^", 6}, {"==", 8}, {"!=", 8},
            {"<=", 8}, {">=", 8}, {"+", 10}, {"-", 10}, {"/", 11}, {"%", 11}};
        int prec = 0;
        if (r[i] == Role::Binary && !inBlock)
            for (const auto &l : levels) if (l.first == x) prec = l.second;
        if (prec > 0)
            places.push_back({i, depth, col, 0, prec});
        else if ((r[i] == Role::Ternary || r[i] == Role::TernaryColon) && !inBlock && i > from)
            places.push_back({i - 1, depth, endAt(i - 1), 5, 1});            // (before the `?` or `:`)
        else if ((x == "." || x == "?.") && !inBlock && i > from && i + 2 < to && t[i + 1].k == K::Word &&
                 is(&t[i + 2], "(") && (is(&t[i - 1], ")") || is(&t[i - 1], "]")))
            places.push_back({i - 1, depth, endAt(i - 1), 4});               // (before a chain's `.`)
        else if (x == "," && (depth > 0 || inBracket || i < lastUnmatched) && !inBlock)
            places.push_back({i, depth, col, 1});
        else if (x == ";" && depth == 0) places.push_back({i, 0, col, 3});  // statements on one line
        if (x == "(" || x == "[") {
            bool empty = i + 1 < to && t[i + 1].k == K::Punct && (t[i + 1].text == ")" || t[i + 1].text == "]");
            // (nor between a `(` and the `[` or map literal it holds: `f({` opens out the literal)
            bool hug = i + 1 < to && (is(&t[i + 1], "[") || (is(&t[i + 1], "{") && r[i + 1] == Role::Literal));
            openPlace.push_back(empty || hug || i + 1 >= to ? -1 : static_cast<long>(places.size()));
            if (openPlace.back() >= 0) places.push_back({i, depth + 1, col, 2});
            open.push_back(x[0]);
        } else if (x == "{") {
            bool literal = r[i] == Role::Literal && i + 1 < to && !is(&t[i + 1], "}") && !semiInside[i - from] &&
                           entries[i - from];
            openPlace.push_back(literal ? static_cast<long>(places.size()) : -1);
            if (literal) places.push_back({i, depth + 1, col, 6});
            open.push_back('{');
        }
        else if ((x == ")" || x == "]" || x == "}") && !open.empty()) {
            if (openPlace.back() >= 0) places[static_cast<size_t>(openPlace.back())].close = col;
            open.pop_back();
            openPlace.pop_back();
        }
    }
    // A bracket's first part: up to its first `,` at its own depth, or its close.
    // (one pass with a stack of the open brackets, each with where its first part
    // ends once known: a scan from each bracket would cost the square of the
    // nesting, a minute for one 96 KB line of `f(f(f(...)))`)
    {
        std::vector<size_t> firstEnd(to - from, to);   // per opening bracket token
        std::vector<size_t> stack;
        for (size_t k = from; k < to; ++k) {
            if (t[k].k != K::Punct) continue;
            const Text &x = t[k].text;
            if (x == "(" || x == "[" || x == "{") stack.push_back(k);
            else if (x == ")" || x == "]" || x == "}") {
                if (stack.empty()) continue;
                if (firstEnd[stack.back() - from] == to) firstEnd[stack.back() - from] = k;
                stack.pop_back();
            } else if (x == "," && !stack.empty() && firstEnd[stack.back() - from] == to) {
                firstEnd[stack.back() - from] = k + 1;
            }
        }
        for (auto &p : places) {
            if (p.kind != 2) continue;
            size_t end = firstEnd[p.at - from];
            if (end > p.at + 1) p.first = endAt(end - 1) - startAt(p.at + 1);
        }
    }
    // (the last token is never a place: nothing would follow the break; nor a
    // bracket that closes within the width: breaking there would not help; nor one
    // whose first part could not fit on the next line either)
    while (!places.empty() && places.back().at + 1 >= to) places.pop_back();
    places.erase(std::remove_if(places.begin(), places.end(),
                                [&](const Place &p) {
                                    return p.kind == 2 && (p.close <= width || indent + 4 + p.first > width);
                                }),
                 places.end());
    // A block written on the line (`try { ... }`, `if (c) { ... }`, a lambda's
    // body): opened out after its `{` (the layout then puts its `}` on a line
    // of its own), the one in the fewest brackets first, then the first.
    {
        size_t pick = std::string::npos;
        int pickDepth = 1 << 30, parens = 0;
        std::vector<size_t> braces;
        for (size_t i = from; i < to; ++i) {
            if (t[i].k != K::Punct) continue;
            const Text &x = t[i].text;
            if (x == "(" || x == "[") ++parens;
            else if (x == ")" || x == "]") --parens;
            else if (x == "{") braces.push_back(i);
            else if (x == "}" && !braces.empty()) {
                size_t o = braces.back();
                braces.pop_back();
                if (r[o] == Role::Literal || o + 1 == i) continue; // a map literal, or `{}`
                int depth = parens;
                if (depth < pickDepth || (depth == pickDepth && o < pick)) { pick = o; pickDepth = depth; }
            }
        }
        if (pick != std::string::npos) { block = true; return {pick}; }
    }
    if (places.empty()) return {};
    auto lastFitting = [&](const std::vector<Place> &at) -> std::vector<size_t> {
        size_t pick = std::string::npos;
        for (const auto &p : at) if (p.end <= width) pick = p.at;
        return {pick == std::string::npos ? at.front().at : pick};
    };
    std::vector<Place> at;
    for (const auto &p : places) if (p.kind == 3) at.push_back(p);
    if (!at.empty()) return lastFitting(at);
    // (the outermost depth first; a depth where only an operator break that does not
    // help is left gives way to the next one in)
    int best = 1 << 30, outermost = 1 << 30;
    for (const auto &p : places) outermost = std::min(outermost, p.depth);
    best = outermost;
    // (the places grouped by depth: a line of `{{{...}}}` has thousands of depths,
    // and a walk of every place for each would cost their square)
    std::vector<int> depths;
    for (const auto &p : places) depths.push_back(p.depth);
    std::sort(depths.begin(), depths.end());
    depths.erase(std::unique(depths.begin(), depths.end()), depths.end());
    std::vector<std::vector<size_t>> atDepth(depths.size());
    for (size_t k = 0; k < places.size(); ++k)
        atDepth[std::lower_bound(depths.begin(), depths.end(), places[k].depth) - depths.begin()].push_back(k);
    auto ofKind = [&](int kind) {
        std::vector<Place> v;
        auto d = std::lower_bound(depths.begin(), depths.end(), best);
        if (d == depths.end() || *d != best) return v;
        for (size_t k : atDepth[d - depths.begin()]) if (places[k].kind == kind) v.push_back(places[k]);
        return v;
    };
    // (an operator break that leaves the first part too long does not help: a chain,
    // a map literal or a bracket goes first, and the operator only when none is there)
    bool anyOperatorFits = false;
    auto operators = [&](bool onlyFitting) -> std::vector<size_t> {
        std::vector<Place> ternary = ofKind(5), ops = ofKind(0);
        if (!ternary.empty()) {                                        // the loosest: its `?` and `:` both
            std::vector<size_t> v;
            for (const auto &p : ternary) v.push_back(p.at);
            return v;
        }
        if (ops.empty()) return {};
        int loosest = 1 << 30;
        for (const auto &p : ops) loosest = std::min(loosest, p.prec);
        std::vector<Place> v;
        for (const auto &p : ops) if (p.prec == loosest) v.push_back(p);
        if (onlyFitting) {
            // (nor one that leaves a scrap on the next line: `... ==` then `0) {`)
            const int lineEnd = endAt(to - 1);
            std::vector<Place> worth;
            for (const auto &p : v) if (lineEnd - p.end >= 12) worth.push_back(p);
            v = worth;
        }
        for (const auto &p : v) if (p.end <= width) anyOperatorFits = true;
        if (onlyFitting && !anyOperatorFits) return {};
        if (v.empty()) return {};
        return lastFitting(v);
    };
    // A map literal opened out: after its `{`, after each of its own commas, and
    // before its `}` (the one in the fewest brackets; the first of those)
    auto literal = [&]() -> std::vector<size_t> {
        std::vector<Place> lits = ofKind(6);
        if (lits.empty()) return {};
        size_t o = lits.front().at;
        std::vector<size_t> v = {o};
        int d = 0;
        for (size_t k = o + 1; k < to; ++k) {
            if (t[k].k != K::Punct) continue;
            const Text &x = t[k].text;
            if (x == "(" || x == "[" || x == "{") ++d;
            else if (x == ")" || x == "]" || x == "}") {
                if (d == 0) { if (k > o + 1) v.push_back(k - 1); break; }
                --d;
            } else if (x == "," && d == 0 && k + 1 < to) v.push_back(k);
        }
        return v;
    };
    auto chain = [&]() -> std::vector<size_t> {
        std::vector<size_t> v;
        for (const auto &p : ofKind(4)) v.push_back(p.at);
        return v;
    };
    // (inside brackets, the commas first; then, as outside, the loosest operator
    // before a chain, which binds tighter than any operator)
    // (deeper in, only a chain or a map literal: breaking an inner call's arguments
    // or an operator in brackets, `f(a +\n b)`, would read worse than the outer
    // operator that does not fit)
    for (int d : depths) {
        best = d;
        bool outer = d == outermost;
        if (outer) {
            std::vector<Place> commas = ofKind(1);
            if (!commas.empty()) return lastFitting(commas);
        }
        std::vector<size_t> pick = outer ? operators(true) : std::vector<size_t>{};
        if (pick.empty()) pick = chain();
        if (pick.empty()) pick = literal();
        if (!pick.empty()) return pick;
        if (outer) {
            if (!ofKind(0).empty() || !ofKind(5).empty()) continue;   // (the operator, if nothing deeper)
            std::vector<Place> brackets = ofKind(2);
            if (!brackets.empty()) return lastFitting(brackets);
        }
    }
    best = outermost;
    std::vector<size_t> ops = operators(false);
    if (!ops.empty()) return ops;
    std::vector<Place> brackets = ofKind(2);
    return brackets.empty() ? std::vector<size_t>{} : lastFitting(brackets);
}

} // namespace

std::string wrapLongLines(const std::string &src, int width, bool &changed, bool *opened, WrapMemo *memo) {
    changed = false;
    bool block = false;
    if (opened) *opened = false;
    {
        // (most rounds find every line within the width, or only lines the last
        // round found no place in: that costs one look at each line, not a lexing
        // of the file. A line is wrapped from its own tokens and the brackets open
        // where it starts, which breaks made elsewhere don't change: the same long
        // lines, as many of each, get no place again. A tab counts four, as in lex.)
        bool fresh = false;
        std::unordered_map<std::string_view, int> seen;
        for (size_t a = 0; a < src.size() && !fresh;) {
            size_t b = src.find('\n', a);
            if (b == std::string::npos) b = src.size();
            size_t col = 0;
            for (size_t k = a; k < b; ++k) col += src[k] == '\t' ? 4 : 1;
            if (col > static_cast<size_t>(width)) {
                std::string_view line(src.data() + a, b - a);
                if (!memo) { fresh = true; break; }
                auto it = memo->stuck.find(line);
                if (it == memo->stuck.end() || ++seen[line] > it->second) fresh = true;
            }
            a = b + 1;
        }
        if (!fresh) return src;
    }
    if (memo) memo->stuck.clear();
    Toks t = lex(src);
    std::vector<Role> r = roles(t);
    std::vector<size_t> m = partners(t);
    for (size_t k = 0; k < t.size(); ++k)
        if (r[k] == Role::Literal && m[k] != std::string::npos) r[m[k]] = Role::Literal;
    std::string out;
    std::vector<size_t> stack; // the brackets open at each line's start
    size_t i = 0;
    while (i < t.size()) {
        size_t end = i;
        while (end < t.size() && t[end].k != K::Newline) ++end;
        bool inBracket = !stack.empty() && (t[stack.back()].text != "{" || r[stack.back()] == Role::Literal);
        for (size_t k = i; k < end; ++k) {
            if (t[k].k != K::Punct) continue;
            const Text &x = t[k].text;
            if (x == "(" || x == "[" || x == "{") stack.push_back(k);
            else if ((x == ")" || x == "]" || x == "}") && !stack.empty()) stack.pop_back();
        }
        int len = 0;
        bool atomic = false; // a token spanning lines, or one that keeps a line as written
        for (size_t k = i; k < end; ++k) {
            len += static_cast<int>(t[k].ws.size() + t[k].text.size());
            if (t[k].text.find('\n') != std::string::npos || t[k].k == K::CBlock) atomic = true;
        }
        bool skip = atomic || len <= width || i == end ||
                    (t[i].k == K::Word && (t[i].text == "import" || t[i].text == "use")) || t[i].k == K::Comment;
        // A line ending in a comment keeps its shape: the comment is about the
        // line (a declaration's doc, an `allow(...)`, why a `catch` is empty),
        // and a break would part it from what it explains.
        if (end > i + 1 && t[end - 1].k == K::Comment && t[end - 1].text.rfind("//", 0) == 0) skip = true;
        std::vector<size_t> at = skip ? std::vector<size_t>{} : wrapPoints(t, r, i, end, width, inBracket, block);
        size_t lineStart = out.size();
        std::set<size_t> breaks(at.begin(), at.end());
        for (size_t k = i; k < end; ++k) {
            out += (k == i || !breaks.count(k - 1)) ? t[k].ws : "";
            out += t[k].text;
            if (breaks.count(k)) { out += "\n"; changed = true; }
        }
        if (memo && at.empty() && len > width) // (as the long-line look above measures it)
            ++memo->stuck[std::string(out, lineStart)];
        if (end < t.size()) out += "\n";
        i = end + 1;
    }
    if (opened) *opened = block && changed;
    return out;
}

// Before anything else: the line breaks that only wrap a statement are taken out,
// so the wrap lays it out afresh (and an earlier wrap, or one by hand, never
// piles up into a staircase). A break is taken out when it stands
//   - inside `( )`, `[ ]` or a map literal's `{ }`, unless that bracket is written
//     open, its closing one on a line of its own: a list or table set out one item
//     per line keeps its breaks after its commas (a map literal gets one after each);
//   - in a statement, after one of the operators the wrap breaks at (`+`, `&&`,
//     `??`, ...), or before a `.` call, `?`, `:`, `&&`, `||` or `??` that goes on
//     with it.
// It stays when a comment, a blank line or a preprocessor line is next to it, and
// before the calls of a chain written one call per line.
std::string reflowGrav(const std::string &src) {
    Toks t = lex(src);
    std::vector<Role> r = roles(t);
    std::vector<size_t> m = partners(t);
    const size_t n = t.size();
    const size_t none = std::string::npos;
    for (size_t i = 0; i < n; ++i)
        if (r[i] == Role::Literal && m[i] != none) r[m[i]] = Role::Literal;
    auto isNl = [&](size_t i) { return i < n && t[i].k == K::Newline; };
    // A call of a chain: `.name(` after a `)` or `]` (line breaks between allowed).
    auto prevCode = [&](size_t i) -> size_t {
        while (i > 0) { --i; if (t[i].k != K::Newline) return i; }
        return none;
    };
    auto callDot = [&](size_t i) {
        if (i + 2 >= n || !(is(&t[i], ".") || is(&t[i], "?.")) || t[i + 1].k != K::Word || !is(&t[i + 2], "("))
            return false;
        size_t p = prevCode(i);
        return p != none && (is(&t[p], ")") || is(&t[p], "]"));
    };
    // Chains: each call linked to the one before it; one written a call per line
    // (two calls or more, each after a line break) keeps its breaks.
    std::vector<size_t> up(n, none), headOf(n, none);
    for (size_t i = 0; i < n; ++i) {
        if (!callDot(i)) continue;
        size_t p = prevCode(i), o = m[p];
        if (o != none && o >= 2 && t[o - 1].k == K::Word && callDot(o - 2)) up[i] = o - 2;
    }
    std::vector<int> calls(n, 0), broken(n, 0);
    for (size_t i = 0; i < n; ++i) {
        if (!callDot(i)) continue;
        size_t h = i;
        while (up[h] != none) h = up[h];
        headOf[i] = h;
        ++calls[h];
        if (isNl(i - 1)) ++broken[h];
    }
    auto vertical = [&](size_t i) { size_t h = headOf[i]; return h != none && calls[h] >= 2 && broken[h] == calls[h]; };
    // A `{` the roles take for a value (after `:`, `(`, `=`, ...) is a map literal
    // only when it is shaped like one: no `;` at its own depth, and each line break
    // there after a `,` or its `{`, or before its `}`. A `case x: { ... }` block or
    // an arm's is not, however its `{` reads.
    std::vector<bool> isMap(n, false);
    for (size_t o = 0; o < n; ++o) {
        if (r[o] != Role::Literal || !is(&t[o], "{") || m[o] == none) continue;
        bool map = true;
        for (size_t k = o + 1; k < m[o] && map; ++k) {
            if (t[k].k == K::Punct && (t[k].text == "(" || t[k].text == "[" || t[k].text == "{") && m[k] != none &&
                m[k] < m[o]) { k = m[k]; continue; }
            if (is(&t[k], ";")) map = false;
            else if (t[k].k == K::Newline && !(is(&t[k - 1], ",") || k - 1 == o || k + 1 == m[o] ||
                                               t[k - 1].k == K::Comment || t[k + 1].k == K::Comment ||
                                               t[k + 1].k == K::Newline || t[k - 1].k == K::Newline))
                map = false;
        }
        isMap[o] = map;
    }
    std::vector<bool> open(n, false); // a bracket written open: its closing one first on its line
    for (size_t i = 0; i < n; ++i)
        if (m[i] != none && m[i] > i && isNl(m[i] - 1)) open[i] = true;
    static const Words joinAfter = {"??", "||", "&&", "|", "^", "==", "!=", "<=", ">=",
                                                    "+", "-", "/", "%"};
    std::vector<size_t> stack; // open brackets
    std::string out;
    bool joined = false; // the last line break was taken out
    for (size_t i = 0; i < n; ++i) {
        const Tok &x = t[i];
        if (x.k == K::Newline) {
            bool soft = false;
            bool hardNext = i + 1 >= n || t[i + 1].k == K::Newline || t[i + 1].k == K::Comment ||
                            t[i + 1].k == K::CBlock;
            bool hardPrev = i == 0 || t[i - 1].k == K::Newline || t[i - 1].k == K::Comment || t[i - 1].k == K::CBlock;
            if (!hardNext && !hardPrev && !(callDot(i + 1) && vertical(i + 1))) {
                size_t in = stack.empty() ? none : stack.back();
                bool valueBracket = in != none && (t[in].text != "{" || isMap[in]);
                if (valueBracket) {
                    bool keep = open[in] && (is(&t[i - 1], ",") || i - 1 == in || m[in] == i + 1);
                    soft = !keep;
                } else {
                    const Tok &p = t[i - 1], &q = t[i + 1];
                    soft = (r[i - 1] == Role::Binary && joinAfter.count(p.text)) || r[i - 1] == Role::Ternary ||
                           r[i - 1] == Role::TernaryColon || callDot(i + 1) ||
                           r[i + 1] == Role::Ternary || r[i + 1] == Role::TernaryColon ||
                           (q.k == K::Punct && (q.text == "&&" || q.text == "||" || q.text == "??"));
                }
            }
            if (soft) { joined = true; continue; }
            out += "\n";
            joined = false;
            continue;
        }
        out += joined ? (out.empty() || out.back() == '\n' ? x.ws : " ") : x.ws;
        joined = false;
        out += x.text;
        if (x.k == K::Punct) {
            if (x.text == "(" || x.text == "[" || x.text == "{") stack.push_back(i);
            else if ((x.text == ")" || x.text == "]" || x.text == "}") && !stack.empty()) stack.pop_back();
            // a map literal written open: an entry per line
            if (x.text == "," && !stack.empty() && isMap[stack.back()] && open[stack.back()] &&
                i + 1 < n && t[i + 1].k != K::Newline && t[i + 1].k != K::Comment)
                out += "\n";
        }
    }
    return out;
}

std::string layoutGrav(const std::string &src) {
    Toks t = lex(src);
    std::vector<Role> r = roles(t);
    std::vector<size_t> m = partners(t);
    for (size_t i = 0; i < t.size(); ++i)
        if (r[i] == Role::Literal && m[i] != std::string::npos) r[m[i]] = Role::Literal;
    // Where to break lines: before token i (breakBefore), and `;`s to drop.
    std::vector<bool> breakBefore(t.size() + 1, false), drop(t.size(), false);
    // (a count of line breaks before each token, so that "a break among (from, to)"
    // costs nothing however far apart they are)
    std::vector<size_t> breaksBefore(t.size() + 1, 0);
    for (size_t k = 0; k < t.size(); ++k)
        breaksBefore[k + 1] = breaksBefore[k] + (t[k].k == K::Newline || spansLines(t[k]) ? 1 : 0);
    auto lineHasBreak = [&](size_t from, size_t to) { // a line break among (from, to)
        return to > from + 1 && breaksBefore[to] > breaksBefore[from + 1];
    };
    // A `{ ... }` on one line spreads over lines when it holds a `;` between
    // statements, or a block that does (worked out innermost first); `{ a; }` stays.
    std::vector<bool> spread(t.size(), false), keepSemis(t.size(), false);
    // A line ending in a comment keeps its blocks on it: the comment is about
    // that line (a declaration's doc, the `// allow(...)` for a lint pointing
    // at it), and spreading the line would move it under the closing `}`.
    std::vector<bool> allows(t.size(), false);
    for (size_t i = 0; i < t.size();) {
        size_t e = i;
        while (e < t.size() && t[e].k != K::Newline) ++e;
        bool a = e > i + 1 && t[e - 1].k == K::Comment && t[e - 1].text.rfind("//", 0) == 0;
        for (size_t k = i; k < e; ++k) allows[k] = a;
        i = e + 1;
    }
    {
        // What each open bracket holds, gathered as it goes (one pass, innermost
        // first): whether a `;` stands at its own depth before the last token, and
        // whether a block inside it, at any depth, is spread.
        struct Open { size_t at; int semis = 0; size_t lastSemi = 0; bool spreadInside = false; };
        std::vector<Open> brackets;
        std::vector<size_t> open;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i].k != K::Punct) continue;
            const Text &x = t[i].text;
            if (x == ";") {
                if (!brackets.empty()) { ++brackets.back().semis; brackets.back().lastSemi = i; }
                continue;
            }
            if (x == "(" || x == "[" || x == "{") {
                brackets.push_back({i});
                if (x == "{") open.push_back(i);
                continue;
            }
            if (x != ")" && x != "]" && x != "}") continue;
            if (brackets.empty()) continue;
            Open b = brackets.back();
            brackets.pop_back();
            if (x == "}" && !open.empty()) {
                size_t o = open.back();
                open.pop_back();
                if (o == b.at && m[o] == i && !lineHasBreak(o, i) && !allows[o]) {
                    bool body = o + 1 < i && declBody(t, r, m, o);
                    bool semi = b.semis > 1 || (b.semis == 1 && b.lastSemi + 1 < i); // (not one ending the block)
                    spread[o] = b.spreadInside || semi;
                    if (body && !spread[o]) spread[o] = keepSemis[o] = true;  // a declared function's one-line body
                }
                if (spread[o]) b.spreadInside = true;
            }
            if (b.spreadInside && !brackets.empty()) brackets.back().spreadInside = true;
        }
    }
    // codeBefore[c]: whether a token other than a closing bracket comes before c on
    // its line (one pass, not a walk back from each `}` past `}}}}`)
    std::vector<bool> codeBefore(t.size(), false);
    for (size_t j = 1; j < t.size(); ++j) {
        const Tok &p = t[j - 1];
        if (p.k == K::Newline) continue;
        bool closer = p.k == K::Punct && (p.text == "}" || p.text == ")" || p.text == "]");
        codeBefore[j] = !closer || codeBefore[j - 1];
    }
    for (size_t i = 0; i < t.size(); ++i) {
        if (!is(&t[i], "{") || m[i] == std::string::npos) continue;
        size_t close = m[i];
        if (!lineHasBreak(i, close)) {
            if (!spread[i]) continue;
            // `{ a; b }` on one line: a statement per line.
            if (i + 1 < close) breakBefore[i + 1] = true;
            const int depth = 0;
            // (the tokens at the block's own depth: a bracket inside is passed over to
            // its partner in one step, so nested blocks don't each walk the others)
            for (size_t s = i + 1; s < close; ++s) {
                if (t[s].k != K::Punct) continue;
                const Text &op = t[s].text;
                if ((op == "(" || op == "[" || op == "{") && m[s] != std::string::npos && m[s] < close) s = m[s];
                const Text &x = t[s].text;
                if (x == "}" && depth == 0 && r[s] != Role::Literal && s + 1 < close && t[s + 1].k == K::Word) {
                    static const Words joined = {"else", "catch", "finally", "while", "is", "as"};
                    if (!joined.count(t[s + 1].text)) breakBefore[s + 1] = true; // `{ ... } next()`
                }
                if (x != ";" || depth != 0) continue;
                if (s + 1 < close) breakBefore[s + 1] = true;
                const Tok *before = s > 0 ? &t[s - 1] : nullptr, *after = &t[s + 1];
                bool bare = before && before->k == K::Word &&
                            (before->text == "return" || before->text == "break" || before->text == "continue" ||
                             before->text == "yield");
                bool startsClean = s + 1 == close || after->k == K::Word || is(after, "(") || is(after, "[");
                drop[s] = !keepSemis[i] && (!bare || s + 1 == close) && startsClean;
            }
            breakBefore[close] = true;
            continue;
        }
        // `{` with code after it on its line, running past the line.
        size_t k = i + 1;
        if (k < t.size() && t[k].k != K::Newline && t[k].k != K::Comment) breakBefore[k] = true;
        // `}` after other code on its line.
        if (codeBefore[close]) breakBefore[close] = true;
    }
    std::string out;
    const Tok *prev = nullptr;
    Role prevRole = Role::Plain;
    for (size_t i = 0; i < t.size(); ++i) {
        const Tok &x = t[i];
        if (drop[i]) continue;
        if (x.k == K::Newline) {
            out += "\n";
            prev = nullptr;
            continue;
        }
        if (breakBefore[i] && prev) {
            out += "\n";
            prev = nullptr;
        }
        if (!prev) out += out.empty() || out.back() == '\n' ? x.ws : ""; // (the indent pass redoes it)
        else {
            std::string_view g = gap(*prev, prevRole, x, r[i]);
            out += g == " " && x.ws.size() > 1 ? std::string_view(x.ws) : g; // (wider gaps line things up, or part statements)
        }
        out += x.text;
        prev = &x;
        prevRole = r[i];
    }
    return out;
}

// The tokens a formatted file must keep: all but line breaks and `;` (which the
// layout may add or drop), comments and inline C compared without their
// whitespace (they are re-indented). Kept as two 64-bit hashes of the sequence
// (each token's text and its end), so that only one side's tokens are in memory at
// a time.
struct Meaning { unsigned long long a = 1469598103934665603ULL, b = 0x9e3779b97f4a7c15ULL; size_t n = 0; };
static Meaning meaning(const std::string &src) {
    Meaning h;
    auto add = [&](unsigned char c) {
        h.a = (h.a ^ c) * 1099511628211ULL;                                   // FNV-1a
        h.b = (h.b + c + 1) * 0xff51afd7ed558ccdULL; h.b ^= h.b >> 29;        // a multiply-xor mix
    };
    for (const Tok &x : lex(src)) {
        if (x.k == K::Newline || (x.k == K::Punct && x.text == ";")) continue;
        bool squeeze = x.k == K::Comment || x.k == K::CBlock;
        for (char c : x.text)
            if (!squeeze || (c != ' ' && c != '\t' && c != '\n' && c != '\r')) add(static_cast<unsigned char>(c));
        add(0xff);                                                            // (the token's end)
        ++h.n;
    }
    return h;
}

bool sameTokens(const std::string &before, const std::string &after) {
    Meaning x = meaning(before), y = meaning(after);
    return x.n == y.n && x.a == y.a && x.b == y.b;
}

} // namespace grav
