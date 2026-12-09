#include "ast/ast.h"

namespace grav {

const char *binaryOpSymbol(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Sub: return "-";
        case BinaryOp::Mul: return "*";
        case BinaryOp::Div: return "/";
        case BinaryOp::Mod: return "%";
        case BinaryOp::BitAnd: return "&";
        case BinaryOp::BitOr: return "|";
        case BinaryOp::BitXor: return "^";
        case BinaryOp::Shl: return "<<";
        case BinaryOp::Shr: return ">>";
        case BinaryOp::Eq: return "==";
        case BinaryOp::NotEq: return "!=";
        case BinaryOp::Greater: return ">";
        case BinaryOp::Less: return "<";
        case BinaryOp::GreaterEq: return ">=";
        case BinaryOp::LessEq: return "<=";
        case BinaryOp::And: return "&&";
        case BinaryOp::Or: return "||";
        case BinaryOp::Pow: return "**";
    }
    return "?";
}

bool isComparison(BinaryOp op) {
    switch (op) {
        case BinaryOp::Eq:
        case BinaryOp::NotEq:
        case BinaryOp::Greater:
        case BinaryOp::Less:
        case BinaryOp::GreaterEq:
        case BinaryOp::LessEq:
            return true;
        default:
            return false;
    }
}

std::string propertyGetter(const std::string &name) { return "__get_" + name; }
std::string propertySetter(const std::string &name) { return "__set_" + name; }

std::string propertyOf(const std::string &method, bool *isGetter) {
    bool get = method.rfind("__get_", 0) == 0, set = method.rfind("__set_", 0) == 0;
    if ((!get && !set) || method.size() <= 6) return "";
    if (isGetter) *isGetter = get;
    std::string n = method.substr(6);
    if (size_t at = n.find("__"); at != std::string::npos) n = n.substr(0, at); // an overload's suffix
    return n;
}

std::string memberDisplayName(const std::string &method) {
    bool get = false;
    std::string p = propertyOf(method, &get);
    return p.empty() ? method : (get ? "get " : "set ") + p;
}

bool isLogical(BinaryOp op) {
    return op == BinaryOp::And || op == BinaryOp::Or;
}

bool isIntOnly(BinaryOp op) {
    switch (op) {
        case BinaryOp::Mod:
        case BinaryOp::BitAnd:
        case BinaryOp::BitOr:
        case BinaryOp::BitXor:
        case BinaryOp::Shl:
        case BinaryOp::Shr:
            return true;
        default:
            return false;
    }
}

const char *accessName(Access a) {
    switch (a) {
        case Access::Public: return "public";
        case Access::Private: return "private";
        case Access::Protected: return "protected";
    }
    return "public";
}

namespace {
bool isStdNamespace(const std::string &t) { return t == "std" || t.compare(0, 4, "std.") == 0; }
} // namespace

namespace {
struct Visitor {
    const std::function<void(Expr &)> &f;
    const std::function<void(Stmt &)> *onStmt = nullptr;
    void block(Block &b) { for (auto &s : b.statements) stmt(s.get()); }
    void stmt(Stmt *s) {
        if (!s) return;
        if (onStmt) (*onStmt)(*s);
        if (auto *x = as<LetStmt>(s)) expr(x->init.get());
        else if (auto *x = as<AssignStmt>(s)) { expr(x->target.get()); expr(x->value.get()); }
        else if (auto *x = as<ReturnStmt>(s)) expr(x->value.get());
        else if (auto *x = as<ExprStmt>(s)) expr(x->expr.get());
        else if (auto *x = as<BlockStmt>(s)) block(x->block);
        else if (auto *x = as<IfStmt>(s)) { expr(x->cond.get()); block(x->thenBlock); stmt(x->elseStmt.get()); }
        else if (auto *x = as<WhileStmt>(s)) { expr(x->cond.get()); block(x->body); }
        else if (auto *x = as<DoWhileStmt>(s)) { block(x->body); expr(x->cond.get()); }
        else if (auto *x = as<ForStmt>(s)) {
            stmt(x->init.get()); expr(x->cond.get()); stmt(x->update.get()); block(x->body);
        } else if (auto *x = as<ForInStmt>(s)) {
            expr(x->lo.get()); expr(x->hi.get()); expr(x->step.get()); block(x->body);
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
            for (auto &c : x->catches) block(c.block);
            block(x->finallyBlock);
        } else if (auto *x = as<DeferStmt>(s)) block(x->body);
    }
    void expr(Expr *e) {
        if (!e) return;
        f(*e);
        if (auto *x = as<BinaryExpr>(e)) { expr(x->left.get()); expr(x->right.get()); }
        else if (auto *x = as<UnaryExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<TernaryExpr>(e)) { expr(x->cond.get()); expr(x->thenExpr.get()); expr(x->elseExpr.get()); }
        else if (auto *x = as<AsExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<IsExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<AwaitExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<AddrOfExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<DerefExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<CoalesceExpr>(e)) { expr(x->left.get()); expr(x->right.get()); }
        else if (auto *x = as<IncDecExpr>(e)) expr(x->target.get());
        else if (auto *x = as<CastExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<SizeofExpr>(e)) expr(x->operand.get());
        else if (auto *x = as<ArrayLiteralExpr>(e)) { for (auto &el : x->elements) expr(el.get()); expr(x->built.get()); }
        else if (auto *x = as<IndexExpr>(e)) {
            expr(x->base.get()); expr(x->index.get());
            for (auto &m : x->more) expr(m.get());
            expr(x->sliceHi.get());
        }
        else if (auto *x = as<NewExpr>(e)) { for (auto &a : x->args) expr(a.get()); }
        else if (auto *x = as<StructLiteralExpr>(e)) { for (auto &fi : x->fields) expr(fi.value.get()); }
        else if (auto *x = as<CallExpr>(e)) { expr(x->callee.get()); for (auto &a : x->args) expr(a.get()); }
        else if (auto *x = as<MemberExpr>(e)) { expr(x->object.get()); expr(x->bound.get()); }
        else if (auto *x = as<LambdaExpr>(e)) { expr(x->exprBody.get()); block(x->body); }
        else if (auto *x = as<NamedArgExpr>(e)) expr(x->value.get());
        else if (auto *x = as<DefaultArgExpr>(e)) expr(x->value.get());
    }
};
// Like Visitor, but hands out the owning ExprPtr so expressions can be replaced.
struct Rewriter {
    const std::function<void(ExprPtr &)> &f;
    void block(Block &b) { for (auto &s : b.statements) stmt(s.get()); }
    void stmt(Stmt *s) {
        if (!s) return;
        if (auto *x = as<LetStmt>(s)) expr(x->init);
        else if (auto *x = as<AssignStmt>(s)) { expr(x->target); expr(x->value); }
        else if (auto *x = as<ReturnStmt>(s)) expr(x->value);
        else if (auto *x = as<ExprStmt>(s)) expr(x->expr);
        else if (auto *x = as<BlockStmt>(s)) block(x->block);
        else if (auto *x = as<IfStmt>(s)) { expr(x->cond); block(x->thenBlock); stmt(x->elseStmt.get()); }
        else if (auto *x = as<WhileStmt>(s)) { expr(x->cond); block(x->body); }
        else if (auto *x = as<DoWhileStmt>(s)) { block(x->body); expr(x->cond); }
        else if (auto *x = as<ForStmt>(s)) {
            stmt(x->init.get()); expr(x->cond); stmt(x->update.get()); block(x->body);
        } else if (auto *x = as<ForInStmt>(s)) {
            expr(x->lo); expr(x->hi); expr(x->step); block(x->body);
        } else if (auto *x = as<SwitchStmt>(s)) {
            expr(x->subject);
            for (auto &c : x->cases) { expr(c.guard); block(c.body); }
            block(x->defaultBody);
        } else if (auto *x = as<ThrowStmt>(s)) expr(x->value);
        else if (auto *x = as<TryStmt>(s)) {
            block(x->tryBlock);
            for (auto &c : x->catches) block(c.block);
            block(x->finallyBlock);
        } else if (auto *x = as<DeferStmt>(s)) block(x->body);
    }
    void expr(ExprPtr &slot) {
        if (!slot) return;
        f(slot);
        Expr *e = slot.get();
        if (auto *x = as<BinaryExpr>(e)) { expr(x->left); expr(x->right); }
        else if (auto *x = as<UnaryExpr>(e)) expr(x->operand);
        else if (auto *x = as<TernaryExpr>(e)) { expr(x->cond); expr(x->thenExpr); expr(x->elseExpr); }
        else if (auto *x = as<AsExpr>(e)) expr(x->operand);
        else if (auto *x = as<IsExpr>(e)) expr(x->operand);
        else if (auto *x = as<AwaitExpr>(e)) expr(x->operand);
        else if (auto *x = as<AddrOfExpr>(e)) expr(x->operand);
        else if (auto *x = as<DerefExpr>(e)) expr(x->operand);
        else if (auto *x = as<CoalesceExpr>(e)) { expr(x->left); expr(x->right); }
        else if (auto *x = as<IncDecExpr>(e)) expr(x->target);
        else if (auto *x = as<CastExpr>(e)) expr(x->operand);
        else if (auto *x = as<SizeofExpr>(e)) expr(x->operand);
        else if (auto *x = as<ArrayLiteralExpr>(e)) { for (auto &el : x->elements) expr(el); expr(x->built); }
        else if (auto *x = as<IndexExpr>(e)) {
            expr(x->base); expr(x->index);
            for (auto &m : x->more) expr(m);
            expr(x->sliceHi);
        }
        else if (auto *x = as<NewExpr>(e)) { for (auto &a : x->args) expr(a); }
        else if (auto *x = as<StructLiteralExpr>(e)) { for (auto &fi : x->fields) expr(fi.value); }
        else if (auto *x = as<CallExpr>(e)) { expr(x->callee); for (auto &a : x->args) expr(a); }
        else if (auto *x = as<MemberExpr>(e)) { expr(x->object); expr(x->bound); }
        else if (auto *x = as<LambdaExpr>(e)) { expr(x->exprBody); block(x->body); }
        else if (auto *x = as<NamedArgExpr>(e)) expr(x->value);
        else if (auto *x = as<DefaultArgExpr>(e)) expr(x->value);
    }
};
} // namespace

const std::vector<std::string> &nameCandidates(const std::string &name, const std::string &ns,
                                               const UseTable &uses) {
    std::string key;
    key.reserve(name.size() + ns.size() + 1);
    key.append(name).push_back('\0');
    key.append(ns);
    auto [it0, fresh] = uses.candidates.try_emplace(std::move(key));
    if (!fresh) return it0->second;
    std::vector<std::string> &out = it0->second;
    std::string level = ns;
    for (;;) {
        out.push_back(level.empty() ? name : level + "." + name);
        auto it = uses.byNamespace.find(level);
        if (it != uses.byNamespace.end()) {
            for (const auto &u : it->second) {           // explicit names and aliases first
                if (u.glob) continue;
                if (name == u.alias) out.push_back(u.target);
                else if (name.size() > u.alias.size() && name.compare(0, u.alias.size(), u.alias) == 0 &&
                         name[u.alias.size()] == '.')
                    out.push_back(u.target + name.substr(u.alias.size())); // namespace alias: col.X
            }
            // Then whole namespaces: the program's and packages' first, the
            // standard library's last. A name std adds later must not hide one
            // a program already gets from its own `use x.*`.
            for (const auto &u : it->second)
                if (u.glob && !isStdNamespace(u.target)) out.push_back(u.target + "." + name);
            for (const auto &u : it->second)
                if (u.glob && isStdNamespace(u.target)) out.push_back(u.target + "." + name);
        }
        if (level.empty()) break;
        auto dot = level.rfind('.');
        level = dot == std::string::npos ? "" : level.substr(0, dot);
    }
    return out;
}

namespace {

// Where `name` (written in `ns`) is found, as nameCandidates orders it: a clash
// only when the first level that has it gets it from two whole-namespace uses.
bool globClash(const std::string &name, const std::string &ns, const UseTable &uses,
               const std::function<bool(const std::string &)> &declared, GlobClash &out) {
    if (name.find('.') != std::string::npos) return false;
    std::string level = ns;
    for (;;) {
        if (declared(level.empty() ? name : level + "." + name)) return false; // its own
        auto it = uses.byNamespace.find(level);
        if (it != uses.byNamespace.end()) {
            for (const auto &u : it->second)
                if (!u.glob && u.alias == name && declared(u.target)) return false; // named on purpose
            std::string first;
            for (const auto &u : it->second) {
                if (!u.glob || isStdNamespace(u.target)) continue;
                std::string fq = u.target + "." + name;
                if (!declared(fq) || fq == first) continue;
                if (first.empty()) { first = fq; continue; }
                out = {name, first, fq, u.line};
                return true;
            }
            if (!first.empty()) return false;
            for (const auto &u : it->second)
                if (u.glob && declared(u.target + "." + name)) return false;
        }
        if (level.empty()) return false;
        auto dot = level.rfind('.');
        level = dot == std::string::npos ? "" : level.substr(0, dot);
    }
}
} // namespace

std::vector<GlobClash> globClashes(const UseTable &uses, const UseTable &lookedUp,
                                   const std::function<bool(const std::string &)> &declared) {
    std::vector<GlobClash> out;
    std::set<std::pair<std::string, int>> seen;
    for (const auto &[key, cands] : lookedUp.candidates) {
        auto z = key.find('\0');
        GlobClash c;
        if (z == std::string::npos || !globClash(key.substr(0, z), key.substr(z + 1), uses, declared, c)) continue;
        if (seen.insert({c.chosen + " " + c.other, c.line}).second) out.push_back(std::move(c));
    }
    return out;
}

void rewriteStmtExprs(Stmt &stmt, const std::function<void(ExprPtr &)> &f) {
    Rewriter v{f};
    v.stmt(&stmt);
}

void rewriteExpr(ExprPtr &slot, const std::function<void(ExprPtr &)> &f) {
    Rewriter v{f};
    v.expr(slot);
}

void rewriteExprs(Program &program, const std::function<void(ExprPtr &)> &f) {
    Rewriter v{f};
    for (auto &d : program.decls) {
        if (auto *fn = as<FunctionDecl>(d.get())) v.block(fn->body);
        else if (auto *c = as<ClassDecl>(d.get())) {
            v.block(c->constructor.body);
            for (auto &x : c->extraCtors) v.block(x.body);
            v.block(c->destructor.body);
            for (auto &m : c->methods) v.block(m.body);
            for (auto &sf : c->staticFields) v.expr(sf.init);
        } else if (auto *g = as<GlobalVarDecl>(d.get())) v.expr(g->init);
        else if (auto *t = as<TestDecl>(d.get())) v.block(t->body);
    }
}

void visitBlockExprs(Block &block, const std::function<void(Expr &)> &f) {
    Visitor v{f};
    v.block(block);
}

void visitStmt(Stmt &stmt, const std::function<void(Stmt &)> &onStmt,
               const std::function<void(Expr &)> &f) {
    Visitor v{f, &onStmt};
    v.stmt(&stmt);
}

void visitExpr(Expr &expr, const std::function<void(Expr &)> &f) {
    Visitor v{f};
    v.expr(&expr);
}

void visitDeclExprs(Decl &d, const std::function<void(Expr &)> &f) {
    Visitor v{f};
    if (auto *fn = as<FunctionDecl>(&d)) v.block(fn->body);
    else if (auto *c = as<ClassDecl>(&d)) {
        v.block(c->constructor.body);
        for (auto &x : c->extraCtors) v.block(x.body);
        v.block(c->destructor.body);
        for (auto &m : c->methods) v.block(m.body);
        for (auto &sf : c->staticFields) v.expr(sf.init.get());
    } else if (auto *g = as<GlobalVarDecl>(&d)) v.expr(g->init.get());
    else if (auto *t = as<TestDecl>(&d)) v.block(t->body);
}

void visitExprs(Program &program, const std::function<void(Expr &)> &f) {
    for (auto &d : program.decls) visitDeclExprs(*d, f);
}

} // namespace grav
