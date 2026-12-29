#include "sema/throws.h"

#include <set>

namespace grav {

namespace {
std::string lastPart(const std::string &n) {
    auto dot = n.rfind('.');
    return dot == std::string::npos ? n : n.substr(dot + 1);
}
// `throw new ValueError("Array: no memory for ...")`, and a collection past the int range:
// like a fault, on nearly every line that adds to something, and it never happens.
bool outOfMemory(const ThrowStmt &t) {
    bool found = false;
    if (t.value)
        visitExpr(*t.value, [&](Expr &e) {
            auto *l = as<StringLiteralExpr>(&e);
            if (l && (l->value.find("no memory") != std::string::npos || l->value.find("more than 2147483647") != std::string::npos))
                found = true;
        });
    return found;
}
// A `try` that lets nothing its body throws through.
bool catchesAll(const TryStmt &t) {
    for (const auto &c : t.catches)
        if (c.type.isNamed() && c.type.name == "std.core.Exception") return true;
    return false;
}
} // namespace

void Throws::index() {
    if (indexed_) return;
    indexed_ = true;
    for (auto &d : program_.decls) {
        if (auto *f = as<FunctionDecl>(d.get())) fns_[f->fqName].push_back(f);
        else if (auto *c = as<ClassDecl>(d.get())) {
            classes_[c->fqName] = c;
            classes_.emplace(c->name, c);
        }
    }
    for (auto &d : program_.decls)
        if (auto *c = as<ClassDecl>(d.get())) {
            if (!c->baseName.empty()) children_[lastPart(c->baseName)].push_back(c);
            for (const auto &i : c->interfaceNames) if (!i.empty()) children_[lastPart(i)].push_back(c);
        }
}

ClassDecl *Throws::cls(const std::string &name) {
    index();
    auto it = classes_.find(name);
    if (it == classes_.end()) it = classes_.find(lastPart(name));
    return it == classes_.end() ? nullptr : it->second;
}

bool Throws::hasDestructor(const std::string &name) {
    ClassDecl *c = cls(name);
    for (int g = 0; c && g < 100; ++g) {
        if (c->destructor.present) return true;
        c = c->baseName.empty() ? nullptr : cls(c->baseName);
    }
    return false;
}

std::string Throws::from(std::vector<StmtPtr> &st, size_t from) {
    std::string what;
    for (size_t i = from; i < st.size(); ++i)
        if (stmt(*st[i], true, what)) return what;
    return "";
}

// (a body being looked at, reached again through recursion, throws only if the rest of it does)
bool Throws::body(Block &b) {
    auto [it, fresh] = known_.emplace(&b, false);
    if (!fresh) return it->second;
    std::string what;
    bool r = false;
    for (auto &s : b.statements) if (stmt(*s, false, what)) { r = true; break; }
    known_[&b] = r;
    return r;
}

// `direct`: in the block asked about, where a call of a function value may be one that
// throws. (Elsewhere the lambda's own body, seen where it is written, tells.)
bool Throws::stmt(Stmt &s, bool direct, std::string &what) {
    std::set<const void *> caught; // what runs inside a `try` that catches everything
    bool found = false;
    visitStmt(s, [&](Stmt &x) {
        if (found || caught.count(&x)) return;
        if (auto *t = as<TryStmt>(&x); t && catchesAll(*t))
            for (auto &in : t->tryBlock.statements)
                visitStmt(*in, [&](Stmt &y) { caught.insert(&y); }, [&](Expr &y) { caught.insert(&y); });
        if (auto *t = as<ThrowStmt>(&x); t && !outOfMemory(*t)) { found = true; what = "the `throw`"; }
    }, [&](Expr &e) {
        if (found || caught.count(&e) || !expr(e, direct)) return;
        found = true;
        auto *c = as<CallExpr>(&e);
        auto *n = c ? as<NameExpr>(c->callee.get()) : nullptr;
        auto *m = c ? as<MemberExpr>(c->callee.get()) : nullptr;
        auto *w = as<NewExpr>(&e);
        what = n ? "`" + n->name + "(...)`" : m ? "`" + m->member + "(...)`"
             : w ? "`new " + lastPart(w->className.substr(0, w->className.find('$'))) + "(...)`" : "a call";
    });
    return found;
}

bool Throws::overridden(const std::string &name, const std::string &m, int depth) {
    if (depth > 32) return false;
    auto it = children_.find(lastPart(name));
    if (it == children_.end()) return false;
    for (ClassDecl *c : it->second) {
        for (auto &x : c->methods) if (x.name == m && body(x.body)) return true;
        if (overridden(c->fqName, m, depth + 1)) return true;
    }
    return false;
}

bool Throws::method(const std::string &name, const std::string &m, bool virt) {
    index();
    ClassDecl *c = cls(name);
    for (int g = 0; c && g < 100; ++g) {
        bool here = false;
        for (auto &x : c->methods)
            if (x.name == m) {
                if (body(x.body)) return true;
                here = true;
            }
        if (here) break;
        c = c->baseName.empty() ? nullptr : cls(c->baseName);
    }
    return virt && overridden(name, m, 0);
}

bool Throws::expr(Expr &e, bool direct) {
    index();
    if (auto *c = as<CallExpr>(&e)) {
        switch (c->kind) {
            case CallKind::FreeFunction: {
                auto it = fns_.find(c->targetName);
                if (it == fns_.end()) return false;
                for (FunctionDecl *f : it->second)
                    if (f->overloadIndex == c->resolvedOverload) return !f->isAsync && body(f->body);
                return false;
            }
            case CallKind::StaticMethod:
            case CallKind::SuperMethod: return method(c->ownerClass, c->methodName, false);
            case CallKind::InstanceMethod: return method(c->ownerClass, c->methodName, true);
            case CallKind::FnValue: return direct;
            default: return false;
        }
    }
    if (auto *n = as<NewExpr>(&e)) {
        ClassDecl *c = cls(n->className);
        if (!c) return false;
        if (n->ctorIndex <= 0) return c->constructor.present && body(c->constructor.body);
        size_t k = static_cast<size_t>(n->ctorIndex) - 1;
        return k < c->extraCtors.size() && body(c->extraCtors[k].body);
    }
    if (auto *b = as<BinaryExpr>(&e))
        return !b->overloadMethod.empty() && method(b->overloadClass, b->overloadMethod, true);
    return false;
}

} // namespace grav
