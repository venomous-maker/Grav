#include "common/stack_guard.h"
#include "parser/parser.h"

#include <algorithm>
#include "lexer/lexer.h"

#include <charconv>
#include <cstdlib>
#include <functional>
#include <unordered_map>

#include "common/diagnostics.h"

namespace grav {

Parser::Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

// ---------------------------------------------------------------------------
// Token cursor
// ---------------------------------------------------------------------------

const Token &Parser::peek() const { return tokens_[pos_]; }

const Token &Parser::peekAt(size_t offset) const {
    size_t i = pos_ + offset;
    if (i >= tokens_.size()) return tokens_.back(); // EOF
    return tokens_[i];
}

const Token &Parser::previous() const { return tokens_[pos_ - 1]; }
bool Parser::atEnd() const { return peek().type == TokenType::EndOfFile; }
bool Parser::check(TokenType type) const { return peek().type == type; }

// A name for a variable, parameter, loop or catch variable: an identifier, or one
// of the keywords nothing else can start there (`type`, `match` not before `(`, ...).
bool Parser::atName(size_t k) const {
    switch (peekAt(k).type) {
        case TokenType::Identifier: case TokenType::Type:
        case TokenType::Trait: case TokenType::Export: case TokenType::Uses:
            return true;
        case TokenType::Match:
            return peekAt(k + 1).type != TokenType::LParen;
        default:
            return false;
    }
}

const Token &Parser::expectName(const char *context) {
    if (atName() && !check(TokenType::Identifier)) return advance();
    return expect(TokenType::Identifier, context);
}

const Token &Parser::advance() {
    if (!atEnd()) pos_++;
    return previous();
}

bool Parser::matchToken(TokenType type) {
    if (!check(type)) return false;
    advance();
    return true;
}

bool Parser::onNewLine() const {
    if (pos_ == 0) return false;
    return peek().line != previous().line;
}

void Parser::fail(const Token &at, const std::string &message) {
    throw GravError("parse", at.line, at.col, message);
}

void Parser::genericCallHint(size_t at) {
    size_t first = at > 32 ? at - 32 : 1;
    for (size_t lt = std::min(at, tokens_.size() - 1); lt >= first && lt > 0; --lt) {
        const Token &name = tokens_[lt - 1];
        if (tokens_[lt].type != TokenType::Less || name.type != TokenType::Identifier) continue;
        std::string args;
        int depth = 1;
        size_t i = lt + 1;
        for (; i < tokens_.size() && depth > 0; ++i) {
            const Token &t = tokens_[i];
            switch (t.type) {
                case TokenType::Less: ++depth; break;
                case TokenType::Greater: --depth; break;
                case TokenType::ShiftRight: depth -= 2; break;
                case TokenType::Identifier: case TokenType::KwInt: case TokenType::KwFloat: case TokenType::KwBool:
                case TokenType::KwString: case TokenType::Comma: case TokenType::Dot: case TokenType::Star:
                case TokenType::Question: break;
                default: depth = -1; break;
            }
            args += t.type == TokenType::Comma ? ", " : t.lexeme;
        }
        if (depth != 0 || i <= at || i >= tokens_.size() || tokens_[i].type != TokenType::LParen) continue;
        fail(name, "type arguments of a call go after '::': write `" + name.lexeme + "::<" + args + "(...)`");
    }
}

const Token &Parser::expect(TokenType type, const char *context) {
    if (check(type)) return advance();
    const Token &t = peek();
    fail(t, std::string("expected ") + tokenTypeName(type) + " " + context +
                ", but found " + tokenTypeName(t.type));
}

const Token &Parser::memberName(const char *context) {
    if (atMemberName()) return advance();
    return expect(TokenType::Identifier, context);
}
bool Parser::atMemberName() const { return check(TokenType::Identifier) || Lexer::isKeyword(peek()); }

std::string Parser::qualify(const std::string &simpleName) const {
    std::string out;
    for (const auto &part : nsStack_) {
        out += part;
        out += '.';
    }
    out += simpleName;
    return out;
}

std::string Parser::parseQualifiedName(const char *context) {
    const Token &first = expect(TokenType::Identifier, context);
    std::string name = first.lexeme;
    if (const std::string *full = nestedType(name)) name = *full; // a type declared in the class
    while (check(TokenType::Dot) && peekAt(1).type == TokenType::Identifier) {
        advance(); // '.'
        name += '.';
        name += advance().lexeme;
    }
    return name;
}

// ---------------------------------------------------------------------------
// Program & top-level declarations
// ---------------------------------------------------------------------------

Program Parser::parseProgram() {
    Program program;
    while (!atEnd()) {
        parseTopLevel(program);
    }
    // The declaration surface: every token outside function bodies.
    std::sort(bodyRanges_.begin(), bodyRanges_.end());
    unsigned long long h = 1469598103934665603ULL;
    size_t r = 0;
    for (size_t i = 0; i < tokens_.size(); ++i) {
        while (r < bodyRanges_.size() && bodyRanges_[r].second <= i) ++r;
        if (r < bodyRanges_.size() && bodyRanges_[r].first <= i) { i = bodyRanges_[r].second - 1; continue; }
        h = hashMix(h, static_cast<unsigned long long>(tokens_[i].type));
        for (unsigned char ch : tokens_[i].lexeme) h = (h ^ ch) * 1099511628211ULL;
    }
    program.surfaceHash = h;
    if (asyncMethods_) {
        // What an `async fn` method runs its body through (see asyncMethod).
        Token at = tokens_.back();
        auto saved = nsStack_;
        nsStack_.clear();
        parseGenerated("async fn __gravAsync<T>(body: fn() -> T) -> T { return body() }\n"
                       "async fn __gravAsyncVoid(body: fn()) { body() }\n", at, program);
        nsStack_ = saved;
    }
    return program;
}

// A function, method, constructor, destructor, accessor or test body, whose token
// range is left out of the declaration surface (see Program::surfaceHash).
Block Parser::parseBodyBlock() {
    size_t from = pos_;
    Block b = parseBlock();
    bodyRanges_.push_back({from, pos_});
    return b;
}

unsigned long long Parser::hashMix(unsigned long long h, unsigned long long v) {
    for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (8 * i)) & 0xff)) * 1099511628211ULL;
    return h;
}

void Parser::parseTopLevel(Program &program) {
    size_t scopeFrom = pos_, declsBefore = program.decls.size();
    nextBlockVars_.clear(); // (left by a declaration without a body)
    parseTopLevelDecl(program);
    // Each function's and class's text, with its tokens' places relative to its
    // start: what an inference made inside it depends on, besides the surface.
    if (scopeFrom >= tokens_.size() || pos_ <= scopeFrom) return;
    int startLine = tokens_[scopeFrom].line;
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = scopeFrom; i < pos_ && i < tokens_.size(); ++i) {
        h = hashMix(h, static_cast<unsigned long long>(tokens_[i].type));
        h = hashMix(h, static_cast<unsigned long long>(tokens_[i].line - startLine));
        h = hashMix(h, static_cast<unsigned long long>(tokens_[i].col));
        for (unsigned char ch : tokens_[i].lexeme) h = (h ^ ch) * 1099511628211ULL;
    }
    for (size_t d = declsBefore; d < program.decls.size(); ++d) {
        Decl *decl = program.decls[d].get();
        if (as<FunctionDecl>(decl) || as<ClassDecl>(decl))
            program.scopes.emplace(decl->fqName, Program::ScopeHash{h, startLine});
        auto members = classMembers_.find(decl->fqName);
        if (members == classMembers_.end()) continue;
        for (const auto &m : members->second) {
            program.scopes.emplace(m.key, Program::ScopeHash{m.hash, m.firstLine});
            program.members[decl->fqName].push_back({m.firstLine, m.lastLine, m.key});
        }
        classMembers_.erase(members);
    }
}

void Parser::parseTopLevelDecl(Program &program) {
    // Optional leading `@Decorator`s and an `export` modifier. These are metadata
    // only (every top-level name is already visible); they attach to the decl.
    std::vector<Decorator> decorators;
    bool exported = false;
    while (check(TokenType::At) || check(TokenType::Export)) {
        if (matchToken(TokenType::Export)) { exported = true; continue; }
        for (auto &d : parseDecorators()) decorators.push_back(std::move(d));
    }
    bool decorated = !decorators.empty() || exported;

    size_t before = program.decls.size();
    switch (peek().type) {
        case TokenType::Namespace:
            if (decorated) fail(peek(), "decorators/'export' cannot be applied to a namespace");
            parseNamespace(program);
            return;
        case TokenType::Class: program.decls.push_back(parseClass(false)); break;
        case TokenType::Identifier:
            // `use std.collections.*` / `use a.b.C as D` — contextual.
            if (peek().lexeme == "use" && peekAt(1).type == TokenType::Identifier) {
                parseUse(program);
                return;
            }
            // `test "name" { ... }` — contextual: a unit test; `bench "name" { ... }`: a benchmark.
            if ((peek().lexeme == "test" || peek().lexeme == "bench") && peekAt(1).type == TokenType::StringLiteral) {
                const Token &kw = advance();
                auto t = std::make_unique<TestDecl>();
                t->line = kw.line; t->col = kw.col;
                t->isBench = kw.lexeme == "bench";
                t->name = advance().lexeme;
                t->fqName = qualify((t->isBench ? "bench$" : "test$") + std::to_string(kw.line));
                t->body = parseBodyBlock();
                program.decls.push_back(std::move(t));
                break;
            }
            // `final class X` — contextual: the class cannot be extended.
            if (peek().lexeme == "final" && peekAt(1).type == TokenType::Class) {
                advance();
                program.decls.push_back(parseClass(false));
                static_cast<ClassDecl *>(program.decls.back().get())->isFinal = true;
                break;
            }
            fail(peek(), std::string("expected a top-level declaration, but found ") +
                             tokenTypeName(peek().type));
        case TokenType::Abstract:
            advance(); // 'abstract'
            program.decls.push_back(parseClass(true));
            break;
        case TokenType::Interface:
        case TokenType::Trait: program.decls.push_back(parseInterface()); break;
        case TokenType::Struct:
            program.decls.push_back(parseStruct()); // (its methods follow it, from pendingDecls_)
            break;
        case TokenType::Enum: parseEnum(program); break;
        case TokenType::Type: program.decls.push_back(parseTypeAlias()); break;
        case TokenType::Const:
        case TokenType::Let: program.decls.push_back(parseGlobalVar()); break;
        case TokenType::Fn: program.decls.push_back(parseFunction(false)); break;
        case TokenType::CBlock: {
            const Token &t = advance();
            auto cb = std::make_unique<CBlockDecl>();
            cb->line = t.line; cb->col = t.col;
            cb->code = t.lexeme;
            program.decls.push_back(std::move(cb));
            break;
        }
        case TokenType::Async:
            advance(); // 'async'
            if (!check(TokenType::Fn))
                fail(peek(), "expected 'fn' after 'async'");
            program.decls.push_back(parseFunction(true));
            break;
        default:
            fail(peek(), std::string("expected a top-level declaration "
                                     "(namespace, class, struct, enum, type, interface, fn, "
                                     "async fn, or abstract class), but found ") +
                             tokenTypeName(peek().type));
    }
    if (program.decls.size() > before) {
        Decl *d = program.decls.back().get();
        d->decorators = std::move(decorators);
        d->exported = exported;
    }
    for (auto &d : pendingDecls_) program.decls.push_back(std::move(d)); // hoisted generic local functions
    pendingDecls_.clear();
}

void Parser::parseUse(Program &program) {
    const Token &kw = advance(); // 'use'
    std::string path = expect(TokenType::Identifier, "after 'use'").lexeme;
    bool glob = false;
    while (check(TokenType::Dot) || check(TokenType::ColonColon)) {
        advance();
        if (check(TokenType::Star)) { advance(); glob = true; break; }
        path += "." + expect(TokenType::Identifier, "in the 'use' path").lexeme;
    }
    UseEntry u;
    u.target = path;
    u.line = kw.line;
    u.glob = glob;
    if (!glob) {
        u.alias = path.substr(path.rfind('.') == std::string::npos ? 0 : path.rfind('.') + 1);
        if (check(TokenType::As) || (check(TokenType::Identifier) && peek().lexeme == "as")) {
            advance();
            u.alias = expect(TokenType::Identifier, "after 'as'").lexeme;
        }
        if (u.alias == path) fail(kw, "'use " + path + "' names nothing new; write `use " + path + ".*` or `use " + path + ".Name`");
    }
    matchToken(TokenType::Semicolon);
    std::string ns;
    for (size_t i = 0; i < nsStack_.size(); ++i) ns += (i ? "." : "") + nsStack_[i];
    // Every file of a program may write the same `use`; one entry does for them all. A name
    // lookup tries (and keeps) a candidate per entry, so repeats would cost a large program
    // gigabytes. The first stays: the order entries are tried in does not change.
    auto &entries = program.uses.byNamespace[ns];
    for (const auto &e : entries)
        if (e.glob == u.glob && e.target == u.target && e.alias == u.alias) return;
    entries.push_back(std::move(u));
    program.uses.candidates.clear();
}

void Parser::parseNamespace(Program &program) {
    advance(); // 'namespace'
    std::string name = parseQualifiedName("after 'namespace'");
    // A dotted namespace name pushes several path segments.
    std::vector<std::string> pushed;
    size_t start = 0;
    for (size_t i = 0; i <= name.size(); ++i) {
        if (i == name.size() || name[i] == '.') {
            pushed.push_back(name.substr(start, i - start));
            start = i + 1;
        }
    }
    for (auto &p : pushed) nsStack_.push_back(p);

    expect(TokenType::LBrace, "to open the namespace body");
    while (!check(TokenType::RBrace) && !atEnd()) {
        parseTopLevel(program);
    }
    expect(TokenType::RBrace, "to close the namespace body");

    for (size_t i = 0; i < pushed.size(); ++i) nsStack_.pop_back();
}

// Built-in type names that are not keywords (long, byte, double, ...): see builtinTypeNamed.
const TypeRef *Parser::builtinTypeName(const std::string &name) { return builtinTypeNamed(name); }

TypeRef Parser::parseType(const char *context) {
    const Token &t = peek();
    stackCheck("parse", t.line, t.col);
    TypeRef base;
    switch (t.type) {
        case TokenType::KwInt: advance(); base = TypeRef::prim(TypeRef::Kind::Int); break;
        case TokenType::KwFloat: advance(); base = TypeRef::prim(TypeRef::Kind::Float); break;
        case TokenType::KwBool: advance(); base = TypeRef::prim(TypeRef::Kind::Bool); break;
        case TokenType::KwString: advance(); base = TypeRef::prim(TypeRef::Kind::String); break;
        case TokenType::KwVoid: advance(); base = TypeRef::prim(TypeRef::Kind::Void); break;
        case TokenType::Self: // `Self` — the implementing type, inside a trait
            advance();
            base = TypeRef::named("Self");
            break;
        case TokenType::LParen: { // `(A, B)` .. `(A, B, C, D)` — a tuple: Pair<A, B> / Triple / Quad
            advance();
            std::vector<TypeRef> parts;
            do { parts.push_back(parseType("for a tuple element")); } while (matchToken(TokenType::Comma));
            expect(TokenType::RParen, "to close the tuple type");
            if (parts.size() < 2 || parts.size() > 4) fail(t, "a tuple type has 2 to 4 elements");
            base = TypeRef::named(parts.size() == 2 ? "Pair" : parts.size() == 3 ? "Triple" : "Quad");
            base.args = std::move(parts);
            break;
        }
        case TokenType::Fn: { // `fn(A, B) -> R` — a function type (R defaults to void)
            advance();
            expect(TokenType::LParen, "after 'fn' in a function type");
            std::vector<TypeRef> ps;
            if (!check(TokenType::RParen)) {
                do { ps.push_back(parseType("for a function-type parameter")); }
                while (matchToken(TokenType::Comma));
            }
            expect(TokenType::RParen, "to close the function type's parameters");
            TypeRef ret = TypeRef::prim(TypeRef::Kind::Void);
            if (matchToken(TokenType::Arrow)) ret = parseType("as the function type's result");
            return TypeRef::function(std::move(ps), std::move(ret)); // no postfix ops
        }
        case TokenType::Identifier: {
            // Built-in numeric / binary type names are recognized only in type
            // position, so they stay usable as ordinary identifiers elsewhere
            // (e.g. a struct field literally named `long`).
            if (const TypeRef *bt = builtinTypeName(t.lexeme)) {
                advance();
                base = *bt;
                break;
            }
            base = TypeRef::named(parseQualifiedName(context));
            // Generic arguments: `Box<int>`, `Pair<int, string>`.
            if (check(TokenType::Less)) base.args = parseTypeArgs();
            // `Future<T>`: the result of an async call, usable in any type position.
            if (base.name == "Future" && base.args.size() == 1) base = TypeRef::future(base.args[0]);
            break;
        }
        default:
            fail(t, std::string("expected a type ") + context + ", but found " +
                        tokenTypeName(t.type));
    }
    // Postfix type operators: `*` makes a pointer (`int*`, `Point**`); `[N]` makes
    // a fixed-length array (`int[8]`, `Point[3]`). They compose left-to-right.
    for (;;) {
        if (check(TokenType::Star) && pointerMarkAhead()) {
            advance();
            base = TypeRef::pointer(base);
        } else if (check(TokenType::LBracket)) {
            advance(); // '['
            // The length: an integer literal, or a constant expression (`N * 2`).
            const Token &n = peek();
            long long len = 0;
            if (n.type == TokenType::RBracket) fail(n, "expected the array length in a `T[N]` type");
            ExprPtr lenExpr = parseExpression();
            if (!foldInt(*lenExpr, len))
                fail(n, "a `T[N]` array length must be an integer literal, or a constant "
                        "expression of `const`s declared above it");
            if (len <= 0) fail(n, "array length must be a positive integer");
            if (len > 0x7fffffff) fail(n, "array length is too large");
            expect(TokenType::RBracket, "to close the array length");
            base = TypeRef::array(base, static_cast<int>(len));
        } else if (check(TokenType::Question) && nullableMarkAhead()) {
            advance(); // `T?`
            base = TypeRef::nullable(base);
        } else {
            break;
        }
    }
    return base;
}

// At `?` after a type: is it `T?` rather than a conditional `cond ? a : b`
// (as in `x as int ? 1 : 2`)? Only a type after `as`/`is` can be followed by a
// conditional; there a nullable mark is followed by what can end a type.
bool Parser::nullableMarkAhead() const {
    if (!typeAfterOperator_ || pos_ + 1 >= tokens_.size()) return true;
    const Token &n = tokens_[pos_ + 1];
    if (n.line != tokens_[pos_].line) return true;
    switch (n.type) {
        case TokenType::Assign: case TokenType::RParen: case TokenType::Comma: case TokenType::Greater:
        case TokenType::ShiftRight: case TokenType::LBrace: case TokenType::RBrace: case TokenType::RBracket:
        case TokenType::Semicolon: case TokenType::EndOfFile: case TokenType::Star: case TokenType::LBracket:
        case TokenType::Question:
            return true;
        default:
            return false;
    }
}

// At `*` after a type: is it `T*` rather than a multiplication (as in
// `x as long * 60000`)? Only a type after `as`/`is` can be followed by `*` the
// operator; there a `*` followed, on its line, by what starts an operand multiplies.
bool Parser::pointerMarkAhead() const {
    if (!typeAfterOperator_ || pos_ + 1 >= tokens_.size()) return true;
    const Token &n = tokens_[pos_ + 1];
    if (n.line != tokens_[pos_].line) return true;
    switch (n.type) {
        case TokenType::Identifier: case TokenType::IntLiteral: case TokenType::FloatLiteral:
        case TokenType::StringLiteral: case TokenType::True: case TokenType::False: case TokenType::Null:
        case TokenType::New: case TokenType::Self: case TokenType::Super: case TokenType::LParen:
        case TokenType::Minus: case TokenType::Bang: case TokenType::Tilde:
            return false;
        default:
            return true;
    }
}

// Closes a `<...>` list. A `>` closes directly; a `>>`/`>=` token is split so the
// first `>` closes this list and the remainder stays for an enclosing list.
void Parser::expectGenericClose() {
    Token &t = tokens_[pos_];
    if (t.type == TokenType::Greater) { advance(); return; }
    if (t.type == TokenType::ShiftRight) { t.type = TokenType::Greater; t.lexeme = ">"; return; }
    if (t.type == TokenType::GreaterEq) { t.type = TokenType::Assign; t.lexeme = "="; return; }
    fail(t, std::string("expected '>' to close type arguments, but found ") +
                tokenTypeName(t.type));
}

std::vector<std::string> Parser::parseTypeParams(std::vector<std::string> *bounds) {
    std::vector<std::string> params;
    if (!matchToken(TokenType::Less)) return params;
    do {
        params.push_back(expect(TokenType::Identifier, "as a type parameter").lexeme);
        // Optional constraint: `T: Bound`.
        std::string b;
        if (matchToken(TokenType::Colon)) {
            b = parseQualifiedName("as a type-parameter bound");
            // A generic bound (`T: Comparable<T>`) is checked by its interface name.
            if (check(TokenType::Less)) (void)parseTypeArgs();
        }
        if (bounds) bounds->push_back(b);
    } while (matchToken(TokenType::Comma));
    expectGenericClose();
    return params;
}

std::vector<TypeRef> Parser::parseTypeArgs() {
    std::vector<TypeRef> args;
    expect(TokenType::Less, "to begin type arguments");
    do {
        args.push_back(parseType("as a type argument"));
    } while (matchToken(TokenType::Comma));
    expectGenericClose();
    return args;
}

std::vector<Param> Parser::parseParams(const char *noVariadic) {
    std::vector<Param> params;
    expect(TokenType::LParen, "to begin the parameter list");
    if (!check(TokenType::RParen)) {
        do {
            Param p;
            if (check(TokenType::Ellipsis)) {
                if (noVariadic) fail(peek(), noVariadic);
                advance(); // '...'
                p.variadic = true;
            }
            p.name = expectName("as a parameter name").lexeme;
            expect(TokenType::Colon, "after the parameter name");
            p.type = parseType("for the parameter");
            if (matchToken(TokenType::Assign)) {
                if (p.variadic) fail(peek(), "a variadic parameter cannot have a default value");
                p.defaultValue = std::shared_ptr<Expr>(parseExpression().release());
            } else if (!params.empty() && params.back().defaultValue && !p.variadic) {
                fail(peek(), "parameter '" + p.name + "' needs a default value: it follows one that has one");
            }
            bool isVar = p.variadic;
            params.push_back(std::move(p));
            if (isVar && check(TokenType::Comma))
                fail(peek(), "a variadic parameter must be the last parameter");
        } while (matchToken(TokenType::Comma));
    }
    expect(TokenType::RParen, "to end the parameter list");
    nextBlockVars_.clear(); // the body's first variables
    for (const auto &p : params) nextBlockVars_.push_back(p.name);
    return params;
}

DeclPtr Parser::parseGlobalVar() {
    const Token &kw = advance(); // 'const' or 'let'
    auto g = std::make_unique<GlobalVarDecl>();
    g->line = kw.line;
    g->col = kw.col;
    g->isConst = (kw.type == TokenType::Const);
    g->name = expect(TokenType::Identifier, "after a global 'const'/'let'").lexeme;
    g->fqName = qualify(g->name);
    if (matchToken(TokenType::Colon)) {
        g->hasDeclaredType = true;
        g->declaredType = parseType("in the global declaration");
        if (g->declaredType.isNamed() && g->declaredType.name == "auto" && g->declaredType.args.empty())
            g->hasDeclaredType = false;
    }
    expect(TokenType::Assign, "after the global name");
    g->init = parseExpression();
    if (long long v = 0; g->isConst && foldInt(*g->init, v)) constInts_[g->fqName] = constInts_[g->name] = v;
    matchToken(TokenType::Semicolon); // optional terminator
    return g;
}

// The value of an integer expression made of literals, constants declared above
// and + - * / % << >> & | ^, if it is one.
bool Parser::foldInt(const Expr &e, long long &out) {
    if (auto *i = as<const IntLiteralExpr>(&e)) { out = i->value; return true; }
    if (auto *n = as<const NameExpr>(&e)) {
        if (!n->typeArgs.empty()) return false;
        for (auto s = localConsts_.rbegin(); s != localConsts_.rend(); ++s) {
            auto lc = s->find(n->name);
            if (lc == s->end()) continue;
            if (!lc->second.second) return false;
            out = lc->second.first;
            lc->second.second->quietUnused = true;
            return true;
        }
        auto it = constInts_.find(qualify(n->name));
        if (it == constInts_.end()) it = constInts_.find(n->name);
        if (it == constInts_.end()) return false;
        out = it->second;
        return true;
    }
    auto *b = as<const BinaryExpr>(&e);
    long long l = 0, r = 0;
    if (!b || !foldInt(*b->left, l) || !foldInt(*b->right, r)) return false;
    switch (b->op) {
        case BinaryOp::Add: out = l + r; return true;
        case BinaryOp::Sub: out = l - r; return true;
        case BinaryOp::Mul: out = l * r; return true;
        case BinaryOp::Div: if (r == 0) return false; out = l / r; return true;
        case BinaryOp::Mod: if (r == 0) return false; out = l % r; return true;
        case BinaryOp::Shl: if (r < 0 || r > 62) return false; out = l << r; return true;
        case BinaryOp::Shr: if (r < 0 || r > 62) return false; out = l >> r; return true;
        case BinaryOp::BitAnd: out = l & r; return true;
        case BinaryOp::BitOr: out = l | r; return true;
        case BinaryOp::BitXor: out = l ^ r; return true;
        default: return false;
    }
}


// After `fn`: whether this declares an extension method, `fn Type.name(...)`
// (`Type` a built-in type, a dotted class name, or one with type arguments).
bool Parser::atExtensionHead() const {
    switch (peek().type) {
        case TokenType::KwInt: case TokenType::KwFloat: case TokenType::KwBool: case TokenType::KwString:
            return peekAt(1).type == TokenType::Dot;
        case TokenType::Identifier: break;
        default: return false;
    }
    size_t j = 0;
    while (peekAt(j).type == TokenType::Identifier && peekAt(j + 1).type == TokenType::Dot) j += 2;
    if (j > 0) return peekAt(j).type == TokenType::Identifier;     // a.B.name
    if (peekAt(1).type != TokenType::Less) return false;
    int depth = 0;                                                  // Box<int>.name
    for (j = 1;; ++j) {
        TokenType t = peekAt(j).type;
        if (t == TokenType::EndOfFile || t == TokenType::LParen || t == TokenType::LBrace) return false;
        if (t == TokenType::Less) ++depth;
        else if (t == TokenType::Greater) { if (--depth == 0) break; }
        else if (t == TokenType::ShiftRight) { depth -= 2; if (depth <= 0) break; }
    }
    return peekAt(j + 1).type == TokenType::Dot;
}

DeclPtr Parser::parseFunction(bool isAsync) {
    const Token &kw = advance(); // 'fn'
    auto fn = std::make_unique<FunctionDecl>();
    fn->line = kw.line;
    fn->col = kw.col;
    fn->isAsync = isAsync;
    if (atExtensionHead()) {
        // `fn Point.norm() -> float { ... self ... }` adds a method to an existing
        // type: the free function `__ext_norm(self: Point)`, which `p.norm()` calls
        // when Point has no `norm` of its own (see TypeChecker::useExtension).
        Param self;
        self.name = "self";
        if (peek().type != TokenType::Identifier) {
            self.type = parseType("as the extended type");
        } else {
            std::string name = advance().lexeme;
            while (check(TokenType::Dot) && peekAt(2).type == TokenType::Dot) {
                advance();
                name += "." + expect(TokenType::Identifier, "in the extended type's name").lexeme;
            }
            if (const TypeRef *b = builtinTypeName(name)) self.type = *b;
            else self.type = TypeRef::named(name);
            if (check(TokenType::Less)) self.type.args = parseTypeArgs();
        }
        expect(TokenType::Dot, "between the extended type and the method's name");
        const Token &mname = expect(TokenType::Identifier, "as the extension method's name");
        fn->name = "__ext_" + mname.lexeme;
        fn->fqName = qualify(fn->name);
        fn->typeParams = parseTypeParams(&fn->typeParamBounds);
        fn->params = parseParams();
        fn->params.insert(fn->params.begin(), std::move(self));
        fn->returnType = matchToken(TokenType::Arrow) ? parseType("as the return type")
                                                      : TypeRef::prim(TypeRef::Kind::Void);
        bool saved = extensionSelf_;
        extensionSelf_ = true;
        fn->body = parseFunctionBody(fn->returnType, kw);
        extensionSelf_ = saved;
        return fn;
    }
    fn->name = expect(TokenType::Identifier, "after 'fn'").lexeme;
    fn->fqName = qualify(fn->name);
    fn->typeParams = parseTypeParams(&fn->typeParamBounds); // optional <T, ...>
    fn->params = parseParams();
    if (matchToken(TokenType::Arrow)) {
        fn->returnType = parseType("as the return type");
    } else {
        fn->returnType = TypeRef::prim(TypeRef::Kind::Void);
    }
    fn->body = parseFunctionBody(fn->returnType, kw);
    return fn;
}

DeclPtr Parser::parseInterface() {
    const Token &kw = advance(); // 'interface' or 'trait'
    auto iface = std::make_unique<InterfaceDecl>();
    iface->line = kw.line;
    iface->col = kw.col;
    iface->isTrait = kw.type == TokenType::Trait;
    const char *what = iface->isTrait ? "trait" : "interface";
    iface->name = expect(TokenType::Identifier, (std::string("after '") + what + "'").c_str()).lexeme;
    iface->fqName = qualify(iface->name);
    iface->typeParams = parseTypeParams(&iface->typeParamBounds); // optional <T, ...>
    expect(TokenType::LBrace, (std::string("to open the ") + what + " body").c_str());
    while (!check(TokenType::RBrace) && !atEnd()) {
        if (iface->isTrait) { parseTraitMember(*iface); continue; }
        if (check(TokenType::Identifier) && peekAt(1).type == TokenType::Colon)
            fail(peek(), "an interface has only methods: a 'trait' can have fields");
        iface->methods.push_back(atProperty() ? parseProperty(/*inInterface=*/true) : parseMethod(/*inInterface=*/true));
    }
    expect(TokenType::RBrace, (std::string("to close the ") + what + " body").c_str());
    if (!iface->typeParams.empty() &&
        (!iface->fields.empty() || !iface->staticFields.empty() || !iface->members.empty()))
        fail(kw, "a generic trait can only have public methods: '" + iface->name +
                     "' has fields, static members or private methods");
    return iface;
}

// One member of a trait body. Public instance methods are the trait's interface
// (with or without a default body); fields, static fields and private,
// protected or static methods are state and helpers copied into each class.
void Parser::parseTraitMember(InterfaceDecl &trait) {
    std::vector<Decorator> decos = parseDecorators();
    Access access = Access::Public;
    if (matchToken(TokenType::Private)) access = Access::Private;
    else if (matchToken(TokenType::Protected)) access = Access::Protected;
    else matchToken(TokenType::Public);
    if (check(TokenType::Constructor))
        fail(peek(), "a trait cannot have a constructor: give its fields initializers instead");
    bool isStatic = matchToken(TokenType::Static);
    bool isReadonly = matchToken(TokenType::Readonly);
    if (check(TokenType::Fn) || atProperty()) {
        if (isReadonly) fail(peek(), "'readonly' cannot be applied to a method");
        bool shared = access == Access::Public && !isStatic;
        MethodDecl m = atProperty() ? parseProperty(/*inInterface=*/shared) : parseMethod(/*inInterface=*/shared);
        m.access = access;
        m.isStatic = isStatic;
        m.decorators = std::move(decos);
        (shared ? trait.methods : trait.members).push_back(std::move(m));
        return;
    }
    if (!check(TokenType::Identifier))
        fail(peek(), std::string("expected a field or method in the trait body, but found ") +
                         tokenTypeName(peek().type));
    if (isStatic) {
        trait.staticFields.push_back(parseStaticField(access, isReadonly));
        trait.staticFields.back().decorators = std::move(decos);
        return;
    }
    bool isWeak = false;
    if (peek().lexeme == "weak" && peekAt(1).type == TokenType::Identifier) {
        advance();
        isWeak = true;
    }
    trait.fields.push_back(parseField(access, isReadonly));
    trait.fields.back().isWeak = isWeak;
    trait.fields.back().decorators = std::move(decos);
    matchToken(TokenType::Semicolon);
}

// `static name: T = value` (after `static`) — a class-level field (a C global).
StaticFieldDecl Parser::parseStaticField(Access access, bool readonly) {
    StaticFieldDecl sf;
    sf.access = access;
    sf.isConst = readonly;
    const Token &nm = memberName("as a static field name");
    sf.name = nm.lexeme;
    sf.line = nm.line;
    sf.col = nm.col;
    expect(TokenType::Colon, "after the static field name");
    sf.type = parseType("for the static field");
    expect(TokenType::Assign, "a static field requires an initializer");
    sf.init = parseExpression();
    matchToken(TokenType::Semicolon);
    return sf;
}

DeclPtr Parser::parseStruct() {
    const Token &kw = expect(TokenType::Struct, "to begin a struct");
    auto st = std::make_unique<StructDecl>();
    st->line = kw.line;
    st->col = kw.col;
    st->name = expect(TokenType::Identifier, "after 'struct'").lexeme;
    st->fqName = qualify(st->name);
    st->typeParams = parseTypeParams(&st->typeParamBounds); // optional <T, ...>
    expect(TokenType::LBrace, "to open the struct body");
    while (!check(TokenType::RBrace) && !atEnd()) {
        if (check(TokenType::Fn)) { parseStructMethod(*st); continue; }
        // Fields are `name: type` (always public).
        st->fields.push_back(parseField(Access::Public, /*readonly=*/false));
        if (st->fields.back().init)
            fail(previous(), "a struct field cannot have an initializer: a struct literal gives every field its value");
    }
    expect(TokenType::RBrace, "to close the struct body");
    for (const auto &f : st->fields)
        if (st->methodFns.count(f.name)) fail(kw, "struct '" + st->name + "' has a field and a method named '" + f.name + "'");
    return st;
}

// `fn m(params) -> R { body }` in a struct: the function `S__m(self: S*, params)`.
// In its body `self` is the struct the method was called on (`*self`), so
// assigning a field changes the caller's value.
void Parser::parseStructMethod(StructDecl &st) {
    auto decl = parseFunction(false);
    auto *fn = static_cast<FunctionDecl *>(decl.get());
    if (!fn->typeParams.empty()) fail(previous(), "struct methods cannot have type parameters of their own");
    std::string method = fn->name;
    fn->name = st.name + "__" + method;
    fn->fqName = qualify(fn->name);
    fn->typeParams = st.typeParams;
    fn->typeParamBounds = st.typeParamBounds;
    Param self;
    self.name = "self";
    TypeRef selfT = TypeRef::named(st.name);
    for (const auto &tp : st.typeParams) selfT.args.push_back(TypeRef::named(tp));
    self.type = TypeRef::pointer(selfT);
    fn->params.insert(fn->params.begin(), std::move(self));
    for (auto &stmt : fn->body.statements)
        rewriteStmtExprs(*stmt, [](ExprPtr &slot) {
            if (!as<SelfExpr>(slot.get())) return;
            auto name = std::make_unique<NameExpr>();
            name->name = "self";
            name->line = slot->line; name->col = slot->col;
            auto deref = std::make_unique<DerefExpr>();
            deref->line = slot->line; deref->col = slot->col;
            deref->operand = std::move(name);
            slot = std::move(deref);
        });
    st.methodFns[method] = fn->fqName;
    pendingDecls_.push_back(std::move(decl));
}

DeclPtr Parser::parseTypeAlias() {
    const Token &kw = expect(TokenType::Type, "to begin a type alias");
    auto alias = std::make_unique<TypeAliasDecl>();
    alias->line = kw.line;
    alias->col = kw.col;
    alias->name = expect(TokenType::Identifier, "after 'type'").lexeme;
    alias->fqName = qualify(alias->name);
    alias->typeParams = parseTypeParams(); // optional <T, ...>
    expect(TokenType::Assign, "after the alias name");
    alias->target = parseType("as the aliased type");
    matchToken(TokenType::Semicolon); // optional terminator
    return alias;
}

DeclPtr Parser::parseClass(bool isAbstract) {
    const Token &kw = expect(TokenType::Class, "to begin a class");
    auto cls = std::make_unique<ClassDecl>();
    cls->line = kw.line;
    cls->col = kw.col;
    cls->isAbstract = isAbstract;
    cls->name = expect(TokenType::Identifier, "after 'class'").lexeme;
    cls->fqName = qualify(cls->name);
    cls->typeParams = parseTypeParams(&cls->typeParamBounds); // optional <T, ...>

    if (matchToken(TokenType::Extends)) {
        cls->baseName = parseQualifiedName("after 'extends'");
        if (check(TokenType::Less)) cls->baseArgs = parseTypeArgs(); // extends Base<T>
        // `extends A, B, C` — additional bases are flattened (multiple inheritance).
        while (matchToken(TokenType::Comma)) {
            cls->extraBases.push_back(parseQualifiedName("after ','"));
            cls->extraBaseArgs.push_back(check(TokenType::Less) ? parseTypeArgs()
                                                                : std::vector<TypeRef>{});
        }
    }
    if (matchToken(TokenType::Implements)) {
        do {
            cls->interfaceNames.push_back(parseQualifiedName("after 'implements'"));
            cls->interfaceArgs.push_back(check(TokenType::Less) ? parseTypeArgs()
                                                                : std::vector<TypeRef>{});
        } while (matchToken(TokenType::Comma));
    }
    // Composition: `uses field: Type, ...` — each becomes a private delegate field.
    if (matchToken(TokenType::Uses)) {
        do {
            Param d;
            d.name = expect(TokenType::Identifier, "as a delegate field name").lexeme;
            expect(TokenType::Colon, "after the delegate field name");
            d.type = parseType("for the delegate");
            FieldDecl f;
            f.access = Access::Private;
            f.name = d.name;
            f.type = d.type;
            f.line = cls->line; f.col = cls->col;
            cls->fields.push_back(std::move(f));
            cls->delegates.push_back(std::move(d));
        } while (matchToken(TokenType::Comma));
    }

    expect(TokenType::LBrace, "to open the class body");
    scanNestedTypes(cls->name);
    // Each member's tokens (up to the next member), for reusing inferences per method.
    std::vector<std::pair<size_t, size_t>> memberSpans;
    size_t memberFrom = pos_;
    while (!check(TokenType::RBrace) && !atEnd()) {
        if (pos_ > memberFrom) memberSpans.push_back({memberFrom, pos_});
        memberFrom = pos_;
        // Decorators for the member that follows (read through reflection).
        std::vector<Decorator> decos = parseDecorators();
        // Optional access modifier.
        Access access = Access::Public;
        bool sawAccess = false;
        if (matchToken(TokenType::Public)) { access = Access::Public; sawAccess = true; }
        else if (matchToken(TokenType::Private)) { access = Access::Private; sawAccess = true; }
        else if (matchToken(TokenType::Protected)) { access = Access::Protected; sawAccess = true; }

        if (atNestedType()) {
            // `class Node { ... }` inside `class Tree`: the class Tree.Node, declared
            // in a namespace named after the outer class (beside it, at top level).
            if (sawAccess) fail(previous(), "a nested type has no access modifier: it is public");
            nsStack_.push_back(cls->name);
            Program nested;
            parseTopLevel(nested);
            nsStack_.pop_back();
            if (!decos.empty()) nested.decls.front()->decorators = std::move(decos);
            for (auto &d : nested.decls) pendingDecls_.push_back(std::move(d));
            continue;
        }

        if (check(TokenType::Constructor)) {
            if (sawAccess && access == Access::Protected)
                fail(peek(), "a constructor is public or private, not protected");
            // A second `constructor(...)` is an overload (resolved by argument types).
            if (cls->constructor.present) cls->extraCtors.push_back(parseConstructor());
            else cls->constructor = parseConstructor();
            ConstructorDecl &made = cls->extraCtors.empty() ? cls->constructor : cls->extraCtors.back();
            made.decorators = std::move(decos);
            made.isPrivate = access == Access::Private;
            continue;
        }
        // `destructor() { ... }` (contextual) — runs when `free(obj)` releases it.
        if (check(TokenType::Identifier) && peek().lexeme == "destructor" &&
            peekAt(1).type == TokenType::LParen) {
            const Token &dk = advance();
            if (sawAccess) fail(dk, "destructors cannot have an access modifier");
            if (!decos.empty()) fail(dk, "decorators cannot be applied to a destructor");
            if (cls->destructor.present) fail(dk, "a class can have only one destructor");
            expect(TokenType::LParen, "after 'destructor'");
            expect(TokenType::RParen, "a destructor takes no parameters");
            cls->destructor.present = true;
            cls->destructor.line = dk.line;
            cls->destructor.col = dk.col;
            cls->destructor.body = parseBodyBlock();
            continue;
        }
        // `final fn m()` (contextual) — the method cannot be overridden.
        bool isFinalMethod = false;
        if (check(TokenType::Identifier) && peek().lexeme == "final" &&
            (peekAt(1).type == TokenType::Fn ||
             (peekAt(1).type == TokenType::Identifier && (peekAt(1).lexeme == "get" || peekAt(1).lexeme == "set") &&
              peekAt(2).type == TokenType::Identifier && peekAt(3).type == TokenType::LParen))) {
            advance();
            isFinalMethod = true;
        }

        bool isAbstractMethod = matchToken(TokenType::Abstract);
        bool isStatic = matchToken(TokenType::Static);
        bool isReadonly = matchToken(TokenType::Readonly);
        // `static const LIMIT: int = 10` (or `const LIMIT: int = 10`): a static field
        // that cannot be assigned, the same as `static readonly`.
        const Token &constTok = peek();
        bool isConstField = matchToken(TokenType::Const);
        if (isConstField) {
            if (isReadonly) fail(constTok, "write 'const' or 'readonly', not both");
            if (isAbstractMethod || check(TokenType::Fn) || check(TokenType::Async))
                fail(constTok, "'const' is for fields: `static const NAME: T = value`");
            isStatic = isReadonly = true;
        }
        const Token &asyncTok = peek();
        bool isAsyncMethod = matchToken(TokenType::Async);
        if (isAsyncMethod && !check(TokenType::Fn)) fail(peek(), "expected 'fn' after 'async'");
        if (isAsyncMethod && isAbstractMethod) fail(asyncTok, "an abstract method cannot be 'async' (its overrides may be)");

        if (check(TokenType::Fn) || atProperty()) {
            // Abstract methods have no body (parsed like an interface signature).
            MethodDecl m = atProperty() ? parseProperty(/*inInterface=*/isAbstractMethod)
                                        : parseMethod(/*inInterface=*/isAbstractMethod);
            m.access = access;
            m.isStatic = isStatic;
            m.isAbstract = isAbstractMethod;
            m.isFinal = isFinalMethod;
            if (isAbstractMethod && isFinalMethod)
                fail(peek(), "a method cannot be both 'abstract' and 'final'");
            if (isAbstractMethod && isStatic)
                fail(peek(), "a method cannot be both 'abstract' and 'static'");
            if (isReadonly) fail(peek(), "'readonly' cannot be applied to a method");
            m.decorators = std::move(decos);
            if (isAsyncMethod) asyncMethod(m, asyncTok);
            cls->methods.push_back(std::move(m));
        } else if (check(TokenType::Identifier) || (Lexer::isKeyword(peek()) && peekAt(1).type == TokenType::Colon)) {
            if (isStatic) {
                StaticFieldDecl sf = parseStaticField(access, isReadonly);
                sf.decorators = std::move(decos);
                cls->staticFields.push_back(std::move(sf));
            } else {
                // `weak` is contextual: a modifier only when a field name follows.
                bool isWeak = false;
                if (peek().lexeme == "weak" && peekAt(1).type == TokenType::Identifier) {
                    advance();
                    isWeak = true;
                }
                cls->fields.push_back(parseField(access, isReadonly));
                cls->fields.back().isWeak = isWeak;
                cls->fields.back().decorators = std::move(decos);
                matchToken(TokenType::Semicolon); // `x: int;` is accepted too
            }
        } else {
            fail(peek(), std::string("expected a field or method in the class "
                                     "body, but found ") +
                             tokenTypeName(peek().type));
        }
    }
    if (pos_ > memberFrom) memberSpans.push_back({memberFrom, pos_});
    for (const auto &[from, to] : memberSpans) {
        unsigned long long h = 1469598103934665603ULL;
        int startLine = tokens_[from].line;
        for (size_t i = from; i < to; ++i) {
            h = hashMix(h, static_cast<unsigned long long>(tokens_[i].type));
            h = hashMix(h, static_cast<unsigned long long>(tokens_[i].line - startLine));
            h = hashMix(h, static_cast<unsigned long long>(tokens_[i].col));
            for (unsigned char ch : tokens_[i].lexeme) h = (h ^ ch) * 1099511628211ULL;
        }
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", h);
        classMembers_[cls->fqName].push_back({cls->fqName + "#" + hex, h, startLine, tokens_[to - 1].line});
    }
    expect(TokenType::RBrace, "to close the class body");
    nestedTypes_.pop_back();
    return cls;
}

// At the start of a class body: note the types declared directly in it, so the
// whole body (before their declarations too) can name them without the prefix.
void Parser::scanNestedTypes(const std::string &outer) {
    std::map<std::string, std::string> found;
    int depth = 1;
    for (size_t j = 0; depth > 0; ++j) {
        TokenType t = peekAt(j).type;
        if (t == TokenType::EndOfFile) break;
        if (t == TokenType::LBrace) ++depth;
        else if (t == TokenType::RBrace) --depth;
        else if (depth == 1 && (t == TokenType::Class || t == TokenType::Struct || t == TokenType::Enum ||
                                t == TokenType::Interface || t == TokenType::Trait) &&
                 peekAt(j + 1).type == TokenType::Identifier)
            found[peekAt(j + 1).lexeme] = qualify(outer + "." + peekAt(j + 1).lexeme);
    }
    nestedTypes_.push_back(std::move(found));
}

const std::string *Parser::nestedType(const std::string &name) const {
    for (auto s = nestedTypes_.rbegin(); s != nestedTypes_.rend(); ++s) {
        auto it = s->find(name);
        if (it != s->end()) return &it->second;
    }
    return nullptr;
}

// In a class body, after any decorators and access modifier: a nested type?
bool Parser::atNestedType() const {
    switch (peek().type) {
        case TokenType::Class: case TokenType::Struct: case TokenType::Enum:
        case TokenType::Interface: case TokenType::Trait:
            return peekAt(1).type == TokenType::Identifier;
        case TokenType::Abstract: return peekAt(1).type == TokenType::Class;
        default:
            return peek().type == TokenType::Identifier && peek().lexeme == "final" &&
                   peekAt(1).type == TokenType::Class;
    }
}

// `async fn m(args) -> R { body }` becomes `fn m(args) -> Future<R>` whose body
// hands the old one, as a closure (of `self` and the arguments), to an async free
// function: calling it starts the work on the worker pool, as for `async fn f()`.
void Parser::asyncMethod(MethodDecl &m, const Token &at) {
    // The task can outlive the caller's stack, where variadic arguments live.
    if (!m.params.empty() && m.params.back().variadic)
        fail(at, "an async method cannot have a variadic parameter");
    asyncMethods_ = true;
    TypeRef r = m.returnType;
    auto lam = std::make_unique<LambdaExpr>();
    lam->line = at.line;
    lam->col = at.col;
    lam->body = std::move(m.body);
    auto callee = std::make_unique<NameExpr>();
    callee->line = at.line;
    callee->col = at.col;
    auto call = std::make_unique<CallExpr>();
    call->line = at.line;
    call->col = at.col;
    if (r.isVoid()) {
        callee->name = "__gravAsyncVoid";
    } else {
        callee->name = "__gravAsync";
        lam->hasReturnType = true;
        lam->returnType = r;
        call->typeArgs.push_back(r);
    }
    call->callee = std::move(callee);
    call->args.push_back(std::move(lam));
    auto ret = std::make_unique<ReturnStmt>();
    ret->line = at.line;
    ret->col = at.col;
    ret->value = std::move(call);
    m.body = Block{};
    m.body.statements.push_back(std::move(ret));
    m.returnType = TypeRef::future(r);
}

// A function or method body. One that uses `yield` is a generator: it must return
// Iterator<T>, and becomes `return new Generator<T>(fn(__yield: Yielder<T>) { body })`,
// each `yield v` being `__yield.put(v)` (see std/concurrency/generator.grav).
Block Parser::parseFunctionBody(TypeRef &returnType, const Token &at) {
    yieldScopes_.push_back(1);
    Block body = parseBodyBlock();
    bool yielded = yieldScopes_.back() == 2;
    yieldScopes_.pop_back();
    if (!yielded) return body;
    const std::string &n = returnType.name;
    bool iter = returnType.isNamed() && returnType.args.size() == 1 &&
                (n == "Iterator" || (n.size() > 9 && n.compare(n.size() - 9, 9, ".Iterator") == 0));
    if (!iter) fail(at, "a function that uses 'yield' returns Iterator<T> (T: what it yields)");
    TypeRef elem = returnType.args[0];
    auto lam = std::make_unique<LambdaExpr>();
    lam->line = at.line;
    lam->col = at.col;
    Param p;
    p.name = "__yield";
    p.type = TypeRef::named("std.concurrency.Yielder");
    p.type.args.push_back(elem);
    lam->params.push_back(std::move(p));
    lam->paramTyped.push_back(true);
    lam->hasReturnType = true;
    lam->returnType = TypeRef::prim(TypeRef::Kind::Void);
    lam->body = std::move(body);
    auto gen = std::make_unique<NewExpr>();
    gen->line = at.line;
    gen->col = at.col;
    gen->className = "std.concurrency.Generator";
    gen->typeArgs.push_back(elem);
    gen->args.push_back(std::move(lam));
    auto ret = std::make_unique<ReturnStmt>();
    ret->line = at.line;
    ret->col = at.col;
    ret->value = std::move(gen);
    Block out;
    out.statements.push_back(std::move(ret));
    return out;
}

std::vector<Decorator> Parser::parseDecorators() {
    std::vector<Decorator> out;
    while (check(TokenType::At)) {
        const Token &at = advance();
        Decorator d;
        d.line = at.line;
        d.col = at.col;
        d.name = parseQualifiedName("after '@'");
        if (check(TokenType::LParen)) {
            bool named = false;
            for (auto &e : parseArguments()) {
                DecoratorArg a;
                const Expr *x = e.get();
                if (auto *na = as<const NamedArgExpr>(x)) {    // `length: 255`
                    a.key = na->name;
                    x = na->value.get();
                    for (const auto &o : d.args)
                        if (o.key == a.key) {
                            Token where = peek();
                            where.line = e->line;
                            where.col = e->col;
                            fail(where, "decorator argument '" + a.key + "' is given twice");
                        }
                    named = true;
                } else if (named) {
                    Token where = peek();
                    where.line = e->line;
                    where.col = e->col;
                    fail(where, "a positional decorator argument cannot follow a named one");
                }
                bool neg = false;
                if (auto *b = as<const BinaryExpr>(x); b && b->op == BinaryOp::Sub) {
                    auto *z = as<const IntLiteralExpr>(b->left.get());
                    if (z && z->raw == "0") { neg = true; x = b->right.get(); }   // `-5` is parsed as 0 - 5
                }
                std::function<std::string(const Expr *)> spelled = [&](const Expr *n) -> std::string {
                    if (auto *nm = as<const NameExpr>(n)) return nm->typeArgs.empty() ? nm->name : "";
                    if (auto *m = as<const MemberExpr>(n)) {
                        std::string o = spelled(m->object.get());
                        return o.empty() ? "" : o + "." + m->member;
                    }
                    return "";
                };
                if (auto *s = as<const StringLiteralExpr>(x); s && !neg) {
                    a.kind = DecoratorArg::Kind::String; a.text = s->value;
                } else if (auto *i = as<const IntLiteralExpr>(x)) {
                    a.kind = DecoratorArg::Kind::Int; a.i = neg ? -i->value : i->value;
                } else if (auto *f = as<const FloatLiteralExpr>(x)) {
                    a.kind = DecoratorArg::Kind::Float; a.text = (neg ? "-" : "") + f->raw; a.f = std::strtod(a.text.c_str(), nullptr);
                } else if (auto *bl = as<const BoolLiteralExpr>(x); bl && !neg) {
                    a.kind = DecoratorArg::Kind::Bool; a.b = bl->value;
                } else if (std::string n = neg ? "" : spelled(x); !n.empty()) {
                    a.kind = DecoratorArg::Kind::Name; a.text = n;
                } else {
                    Token where = peek();
                    where.line = e->line;
                    where.col = e->col;
                    fail(where, "a decorator argument is a literal (a string, a number, true or false) or a name");
                }
                d.args.push_back(std::move(a));
            }
        }
        out.push_back(std::move(d));
    }
    return out;
}

FieldDecl Parser::parseField(Access access, bool readonly) {
    FieldDecl f;
    f.access = access;
    f.isReadonly = readonly;
    const Token &name = memberName("as a field name");
    f.name = name.lexeme;
    f.line = name.line;
    f.col = name.col;
    expect(TokenType::Colon, "after the field name");
    f.type = parseType("for the field");
    f.writtenNullable = f.type.isNullable();
    if (matchToken(TokenType::Assign)) f.init = std::shared_ptr<Expr>(parseExpression().release());
    return f;
}

ConstructorDecl Parser::parseConstructor() {
    const Token &kw = advance(); // 'constructor'
    ConstructorDecl ctor;
    ctor.present = true;
    ctor.line = kw.line;
    ctor.col = kw.col;
    ctor.params = parseParams();
    ctor.body = parseBodyBlock();
    return ctor;
}

MethodDecl Parser::parseMethod(bool inInterface) {
    const Token &kw = expect(TokenType::Fn, "to begin a method");
    MethodDecl m;
    m.line = kw.line;
    m.col = kw.col;
    m.name = memberName("after 'fn'").lexeme;
    if (m.name != "operator" && check(TokenType::Less)) m.typeParams = parseTypeParams(&m.typeParamBounds); // generic method
    // `fn operator+(o: T)` — an operator method, stored under a mangled name.
    const bool overloads = m.name == "operator" && !check(TokenType::LParen);
    if (overloads) {
        const Token &op = advance();
        std::string n;
        switch (op.type) {
            case TokenType::Plus: n = "op_add"; break;
            case TokenType::Minus: n = "op_sub"; break;
            case TokenType::Star: n = "op_mul"; break;
            case TokenType::Slash: n = "op_div"; break;
            case TokenType::Percent: n = "op_mod"; break;
            case TokenType::EqEq: n = "op_eq"; break;
            case TokenType::NotEq: n = "op_ne"; break;
            case TokenType::Less: n = "op_lt"; break;
            case TokenType::LessEq: n = "op_le"; break;
            case TokenType::Greater: n = "op_gt"; break;
            case TokenType::GreaterEq: n = "op_ge"; break;
            case TokenType::LBracket:
                expect(TokenType::RBracket, "in 'operator[]'");
                n = matchToken(TokenType::Assign) ? "op_index_set" : "op_index";
                break;
            default: fail(op, "this operator cannot be overloaded");
        }
        m.name = n;
    }
    m.params = parseParams(overloads ? "an operator method cannot have a variadic parameter" : nullptr);
    if (matchToken(TokenType::Arrow)) {
        m.returnType = parseType("as the return type");
    } else {
        m.returnType = TypeRef::prim(TypeRef::Kind::Void);
    }
    if (inInterface) {
        // An interface/trait method with a `{ ... }` body is a *default* method
        // that implementers inherit unless they override it.
        if (check(TokenType::LBrace)) { m.hasBody = true; m.body = parseFunctionBody(m.returnType, kw); }
        else m.hasBody = false;
    } else {
        m.hasBody = true;
        m.body = parseFunctionBody(m.returnType, kw);
    }
    return m;
}

// `get` and `set` are contextual: an accessor when a name and `(` follow.
bool Parser::atProperty() const {
    return check(TokenType::Identifier) && (peek().lexeme == "get" || peek().lexeme == "set") &&
           peekAt(1).type == TokenType::Identifier && peekAt(2).type == TokenType::LParen;
}

// `get name() -> T { ... }` reads `obj.name`; `set name(v: T) { ... }` takes
// `obj.name = v`. They are the methods __get_name and __set_name.
MethodDecl Parser::parseProperty(bool inInterface) {
    const Token &kw = advance(); // 'get' or 'set'
    bool isGet = kw.lexeme == "get";
    MethodDecl m;
    m.line = kw.line;
    m.col = kw.col;
    const Token &nm = expect(TokenType::Identifier, isGet ? "after 'get'" : "after 'set'");
    m.name = isGet ? propertyGetter(nm.lexeme) : propertySetter(nm.lexeme);
    m.params = parseParams("a property's parameter cannot be variadic");
    for (const auto &p : m.params)
        if (p.defaultValue) fail(kw, "a property's parameter cannot have a default");
    if (isGet) {
        if (!m.params.empty()) fail(kw, "a getter takes no parameters: 'get " + nm.lexeme + "()'");
        if (!matchToken(TokenType::Arrow))
            fail(peek(), "a getter needs its type: 'get " + nm.lexeme + "() -> T'");
        m.returnType = parseType("as the property's type");
    } else {
        if (m.params.size() != 1)
            fail(kw, "a setter takes one parameter, the new value: 'set " + nm.lexeme + "(value: T)'");
        if (check(TokenType::Arrow)) fail(peek(), "a setter returns nothing: its type is its parameter's");
        m.returnType = TypeRef::prim(TypeRef::Kind::Void);
    }
    if (inInterface && !check(TokenType::LBrace)) m.hasBody = false;
    else { m.hasBody = true; m.body = parseBodyBlock(); }
    return m;
}

} // namespace grav
