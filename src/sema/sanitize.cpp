#include "sema/sanitize.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace grav {

std::string safeLocalName(const std::string &name) {
    static const std::unordered_set<std::string> reserved = {
        // C keywords (C11) and stdbool macros
        "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else",
        "enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register",
        "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch",
        "typedef", "union", "unsigned", "void", "volatile", "while", "_Bool", "_Complex",
        "_Imaginary", "_Alignas", "_Alignof", "_Atomic", "_Generic", "_Noreturn",
        "_Static_assert", "_Thread_local", "bool", "true", "false", "NULL",
        // C library functions/macros the generated code and runtime call by name
        "printf", "puts", "fputs", "fprintf", "snprintf", "vsnprintf", "fflush", "stdout",
        "stderr", "malloc", "calloc", "realloc", "free", "memcpy", "memcmp", "memset", "strlen",
        "strcmp", "strcpy", "pow", "exit", "abort", "setjmp", "longjmp", "jmp_buf", "va_list",
        "va_start", "va_end", "va_arg", "va_copy", "getchar", "getenv", "getcwd", "main",
        "errno", "assert", "offsetof", "size_t",
    };
    return reserved.count(name) ? name + "_" : name;
}

namespace {

// `code` (inline C) with the identifier `from` spelled `to`, except in strings,
// character constants and comments, and as a member (`p->from`, `.from = 1`).
std::string renameInC(const std::string &code, const std::string &from, const std::string &to) {
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    std::string out;
    size_t i = 0, n = code.size();
    char before = 0; // the last character that is not a space
    while (i < n) {
        char c = code[i];
        size_t end = i + 1;
        if (c == '"' || c == '\'') {
            while (end < n && code[end] != c) end += code[end] == '\\' ? 2 : 1;
            end = std::min(end + 1, n);
        } else if (code.compare(i, 2, "/*") == 0) {
            end = code.find("*/", i + 2);
            end = end == std::string::npos ? n : end + 2;
        } else if (code.compare(i, 2, "//") == 0) {
            end = std::min(code.find('\n', i), n);
        } else if (word(c)) {
            while (end < n && word(code[end])) ++end;
            bool member = before == '.' || (before == '>' && out.find_last_of('-') != std::string::npos &&
                                            out.find_last_not_of(" \t\r\n") == out.find_last_of('-') + 1);
            if (!member && code.compare(i, end - i, from) == 0) {
                out += to;
                before = c;
                i = end;
                continue;
            }
        }
        out.append(code, i, end - i);
        if (!std::isspace((unsigned char)c)) before = code[end - 1];
        i = end;
    }
    return out;
}

// Gives every local of a function, and of the lambdas in it, its C name.
//
// A local that shadows another one gets a name of its own (`x__2`). C has the same
// scopes, but the generated code also names a variable where an inner one hides
// it: what leaves a block early (`return`, `break`, `throw`) releases the outer
// blocks' variables there, and runs their `defer` and `finally` blocks.
class Renamer {
public:
    void function(std::vector<Param> &params, Block &body) {
        scopes_.assign(1, {});
        count_ = 1;
        for (auto &p : params) declare(p.name);
        block(body);
        scopes_.clear();
    }
    void expression(Expr *e) {
        scopes_.assign(1, {});
        count_ = 1;
        expr(e);
        scopes_.clear();
    }

private:
    // What each name written in the source is called in C, innermost scope last.
    std::vector<std::unordered_map<std::string, std::string>> scopes_;
    int count_ = 1; // names made in this function

    const std::string *find(const std::string &name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
            if (auto f = it->find(name); f != it->end()) return &f->second;
        return nullptr;
    }
    void declare(std::string &name) {
        const std::string source = name;
        name = safeLocalName(source);
        if (find(source)) name = source + "__" + std::to_string(++count_);
        scopes_.back()[source] = name;
    }
    void use(std::string &name) const {
        const std::string *c = find(name);
        name = c ? *c : safeLocalName(name);
    }

    void block(Block &b) {
        scopes_.emplace_back();
        for (auto &s : b.statements) stmt(s.get());
        scopes_.pop_back();
    }

    void stmt(Stmt *s) {
        if (!s) return;
        if (auto *x = as<LetStmt>(s)) { expr(x->init.get()); declare(x->name); }
        else if (auto *x = as<AssignStmt>(s)) { expr(x->target.get()); expr(x->value.get()); }
        else if (auto *x = as<ReturnStmt>(s)) expr(x->value.get());
        else if (auto *x = as<ExprStmt>(s)) expr(x->expr.get());
        else if (auto *x = as<BlockStmt>(s)) block(x->block);
        else if (auto *x = as<IfStmt>(s)) {
            expr(x->cond.get()); block(x->thenBlock); stmt(x->elseStmt.get());
        } else if (auto *x = as<WhileStmt>(s)) { expr(x->cond.get()); block(x->body); }
        else if (auto *x = as<DoWhileStmt>(s)) { block(x->body); expr(x->cond.get()); }
        else if (auto *x = as<ForStmt>(s)) {
            scopes_.emplace_back();
            stmt(x->init.get()); expr(x->cond.get()); stmt(x->update.get()); block(x->body);
            scopes_.pop_back();
        } else if (auto *x = as<ForInStmt>(s)) {
            expr(x->lo.get()); expr(x->hi.get()); expr(x->step.get());
            scopes_.emplace_back();
            if (!x->indexVar.empty()) declare(x->indexVar);
            declare(x->var);
            block(x->body);
            scopes_.pop_back();
        } else if (auto *x = as<SwitchStmt>(s)) {
            expr(x->subject.get());
            for (auto &c : x->cases) {
                for (auto &v : c.values) expr(v.get());
                for (auto &h : c.rangeHi) expr(h.get());
                expr(c.guard.get());
                block(c.body);
            }
            block(x->defaultBody);
        } else if (auto *x = as<ThrowStmt>(s)) expr(x->value.get());
        else if (auto *x = as<TryStmt>(s)) {
            block(x->tryBlock);
            for (auto &c : x->catches) {
                scopes_.emplace_back();
                declare(c.var);
                block(c.block);
                scopes_.pop_back();
            }
            block(x->finallyBlock);
        } else if (auto *x = as<DeferStmt>(s)) block(x->body);
    }

    void expr(Expr *e) {
        if (!e) return;
        if (auto *x = as<NameExpr>(e)) {
            // Globals and function references are emitted under their own C names.
            if (x->resolvedGlobal.empty() && x->fnRef.empty()) use(x->name);
        } else if (auto *x = as<CBlockExpr>(e)) {
            // Inline C uses a local's name as it is written in the source.
            std::unordered_set<std::string> seen;
            for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
                for (const auto &[source, c] : *it)
                    if (seen.insert(source).second && c != safeLocalName(source) && x->code.find(source) != std::string::npos)
                        x->code = renameInC(x->code, source, c);
        } else if (auto *x = as<CallExpr>(e)) {
            // A bare-name callee of a free function/builtin is not a local.
            if (x->kind == CallKind::FnValue || !as<NameExpr>(x->callee.get())) expr(x->callee.get());
            for (auto &a : x->args) expr(a.get());
        } else if (auto *x = as<LambdaExpr>(e)) {
            // (a capture is called the same outside, in the environment and inside)
            std::vector<std::string> sources;
            for (auto &c : x->captures) { sources.push_back(c.name); use(c.name); }
            scopes_.emplace_back();
            for (size_t i = 0; i < sources.size(); ++i) scopes_.back()[sources[i]] = x->captures[i].name;
            for (auto &p : x->params) declare(p.name);
            if (!x->selfName.empty()) declare(x->selfName);
            expr(x->exprBody.get());
            block(x->body);
            scopes_.pop_back();
        } else {
            forEachChildExpr(*e, [&](Expr &c) { expr(&c); });
        }
    }
};

} // namespace

void sanitizeIdentifiers(Program &program) {
    Renamer r;
    std::vector<Param> none;
    for (auto &d : program.decls) {
        if (auto *fn = as<FunctionDecl>(d.get())) {
            r.function(fn->params, fn->body);
        } else if (auto *c = as<ClassDecl>(d.get())) {
            r.function(c->constructor.params, c->constructor.body);
            for (auto &x : c->extraCtors) r.function(x.params, x.body);
            r.function(none, c->destructor.body);
            for (auto &m : c->methods) r.function(m.params, m.body);
            for (auto &sf : c->staticFields) r.expression(sf.init.get());
        } else if (auto *g = as<GlobalVarDecl>(d.get())) {
            r.expression(g->init.get());
        } else if (auto *t = as<TestDecl>(d.get())) {
            r.function(none, t->body);
        }
    }
}

} // namespace grav
