// Evaluation order: Grav evaluates operands and arguments left to right, but C
// leaves the order of call arguments, of the two sides of `+`, of initialiser
// elements and so on unspecified. Where it matters (two operands can run code,
// or one can and another reads state it could change) the earlier operands are
// computed into temporaries first: before the statement (hoistTemps), or inside
// a statement expression where the expression is a condition or runs only
// sometimes (emitOrdered).
#include "codegen/codegen.h"
#include "codegen/mangle.h"

namespace grav {

namespace {

// The pieces of a fused string chain (same shape as CodeGen::flattenString).
void chainLeaves(const Expr &e, std::vector<const Expr *> &out) {
    if (auto *b = as<const BinaryExpr>(&e);
        b && b->stringConcat && b->overloadMethod.empty()) {
        chainLeaves(*b->left, out);
        chainLeaves(*b->right, out);
        return;
    }
    if (as<const StringLiteralExpr>(&e)) return;
    if (auto *c = as<const CallExpr>(&e);
        c && c->kind == CallKind::Builtin && c->targetName == "str" && c->args.size() == 1 &&
        c->args[0]->type.kind == TypeRef::Kind::String) {
        chainLeaves(*c->args[0], out);
        return;
    }
    out.push_back(&e);
}

} // namespace

// The value a string-chain piece formats: `str(x)` of a non-string formats x itself.
static const Expr *pieceValue(const Expr *l) {
    if (auto *c = as<const CallExpr>(l);
        c && c->kind == CallKind::Builtin && c->targetName == "str" && c->args.size() == 1 &&
        c->args[0]->type.kind != TypeRef::Kind::String)
        return c->args[0].get();
    return l;
}

void CodeGen::orderChain(const Expr &chain, std::vector<const Expr *> &out) const {
    std::vector<const Expr *> leaves;
    chainLeaves(chain, leaves);
    for (auto &l : leaves) l = pieceValue(l);
    orderOperands(leaves, out);
}

// Operands in Grav's order. When two or more can run code, or one can and
// another reads state it could change, each operand that can run code is
// computed into a temporary in turn, and a read that comes before a later call
// is copied first; otherwise only each operand's own insides are ordered.
void CodeGen::orderOperands(const std::vector<const Expr *> &ops, std::vector<const Expr *> &out,
                            bool hoistLast) const {
    int calls = 0, lastCall = -1;
    for (size_t i = 0; i < ops.size(); ++i)
        if (exprMayCall(ops[i])) { calls++; lastCall = static_cast<int>(i); }
    bool earlyRead = false, anyRead = false;
    for (size_t i = 0; i < ops.size(); ++i) {
        if (exprMayCall(ops[i]) || !readsMutable(ops[i])) continue;
        anyRead = true;
        if (static_cast<int>(i) < lastCall) earlyRead = true;
    }
    bool ordered = calls >= 2 || (calls >= 1 && anyRead);
    for (size_t i = 0; i < ops.size(); ++i) {
        const Expr *x = ops[i];
        const TypeRef &t = x->type;
        bool last = i + 1 == ops.size();
        // A stack-promotable `new T(...)` temporary must be hoisted so its storage
        // is declared before the expression. When the operands are not `ordered`,
        // this temporary is the only operand that can run code and no other operand
        // reads order-sensitive state, so hoisting it ahead of the pure operands is
        // observationally identical. (When `ordered`, the normal call path below
        // already hoists it in evaluation order.)
        if (auto *ne = as<const NewExpr>(x); ne && !ordered && stackTemp_.count(ne)) {
            collectHoists(x, out);
            out.push_back(x);
            continue;
        }
        if (!ordered || t.isVoid() || t.isSlice() || (last && !hoistLast)) { collectHoists(x, out); continue; }
        if (exprMayCall(x)) {
            collectHoists(x, out);
            out.push_back(x);
        } else if (earlyRead && static_cast<int>(i) < lastCall && readsMutable(x) && !t.isArray() &&
                   !(t.isNamed() && reg_->isStruct(t.name))) {
            out.push_back(x); // a copy of the value from before the call (not of an aggregate, which may be written through)
        } else {
            collectHoists(x, out);
        }
    }
}

// Does reading `e` depend on state a call could change (fields, elements,
// pointers, globals)? Locals cannot change: closures capture copies.
bool CodeGen::readsMutable(const Expr *e) const {
    if (!e) return false;
    if (e->readsMutableKnown >= 0) return e->readsMutableKnown;
    bool r = readsMutableUncached(e);
    e->readsMutableKnown = r;
    return r;
}
bool CodeGen::readsMutableUncached(const Expr *e) const {
    if (as<const MemberExpr>(e) || as<const IndexExpr>(e) ||
        as<const DerefExpr>(e))
        return true;
    if (auto *n = as<const NameExpr>(e)) return !n->resolvedGlobal.empty();
    if (auto *x = as<const BinaryExpr>(e)) return readsMutable(x->left.get()) || readsMutable(x->right.get());
    if (auto *x = as<const UnaryExpr>(e)) return readsMutable(x->operand.get());
    if (auto *x = as<const AsExpr>(e)) return readsMutable(x->operand.get());
    if (auto *x = as<const CastExpr>(e)) return readsMutable(x->operand.get());
    if (auto *x = as<const TernaryExpr>(e))
        return readsMutable(x->cond.get()) || readsMutable(x->thenExpr.get()) || readsMutable(x->elseExpr.get());
    return false;
}

void CodeGen::collectHoists(const Expr *e, std::vector<const Expr *> &out) const {
    if (!e) return;
    if (auto *b = as<const BinaryExpr>(e)) {
        if (b->stringConcat && b->overloadMethod.empty()) { orderChain(*e, out); return; }
        // The right side of && and || runs only sometimes: it is ordered on its own.
        if (b->op == BinaryOp::And || b->op == BinaryOp::Or) { collectHoists(b->left.get(), out); return; }
        orderOperands({b->left.get(), b->right.get()}, out);
        return;
    }
    if (auto *c = as<const CallExpr>(e)) {
        auto *mem = as<const MemberExpr>(c->callee.get());
        // `a?.m(...)`: the arguments run only for a non-null receiver (ordered on their own).
        if (mem && mem->optional) { collectHoists(mem->object.get(), out); return; }
        if (c->kind == CallKind::Builtin && c->targetName == "print" && c->args.size() == 1) {
            const Expr *a = c->args[0].get();
            if (auto *b = as<const BinaryExpr>(a); b && b->stringConcat)
                orderChain(*a, out); // printed piecewise
            else
                collectHoists(a, out);
            return;
        }
        std::vector<const Expr *> ops;
        // The receiver comes first (a namespace or type path before a free or
        // static function is no value).
        if (mem && c->kind == CallKind::InstanceMethod) ops.push_back(mem->object.get());
        for (const auto &a : c->args) ops.push_back(a.get());
        if (c->kind == CallKind::Builtin) { // emitted specially: only order their insides
            for (const Expr *x : ops) collectHoists(x, out);
            return;
        }
        orderOperands(ops, out);
        return;
    }
    if (auto *x = as<const NewExpr>(e)) {
        std::vector<const Expr *> ops;
        for (const auto &a : x->args) ops.push_back(a.get());
        orderOperands(ops, out);
        return;
    }
    if (auto *x = as<const IndexExpr>(e)) {
        std::vector<const Expr *> ops{x->base.get(), x->index.get()};
        for (const auto &m : x->more) ops.push_back(m.get());
        orderOperands(ops, out);
        return;
    }
    if (auto *x = as<const ArrayLiteralExpr>(e)) {
        std::vector<const Expr *> ops;
        for (const auto &el : x->elements) ops.push_back(el.get());
        orderOperands(ops, out);
        return;
    }
    if (auto *x = as<const StructLiteralExpr>(e)) {
        std::vector<const Expr *> ops;
        for (const auto &f : x->fields) ops.push_back(f.value.get());
        orderOperands(ops, out);
        return;
    }
    // A conditional's branches run only sometimes: they are ordered on their own.
    if (auto *x = as<const TernaryExpr>(e)) { collectHoists(x->cond.get(), out); return; }
    if (auto *x = as<const CoalesceExpr>(e)) { collectHoists(x->left.get(), out); return; }
    if (auto *x = as<const UnaryExpr>(e)) { collectHoists(x->operand.get(), out); return; }
    if (auto *x = as<const AsExpr>(e)) { collectHoists(x->operand.get(), out); return; }
    if (auto *x = as<const CastExpr>(e)) { collectHoists(x->operand.get(), out); return; }
    if (auto *x = as<const IsExpr>(e)) { collectHoists(x->operand.get(), out); return; }
    if (auto *x = as<const MemberExpr>(e)) {
        if (!x->optional) collectHoists(x->object.get(), out);
        return;
    }
    // Literals, names, lambdas (their bodies are separate functions), etc.
}

// A hoisted expression's value. A copied reference to a field, element or
// global is held (on the release list) so the calls after it cannot free it,
// unless nothing in the statement can release anything (hoistUnpinned_).
std::string CodeGen::hoistValue(const Expr &h) const {
    if (isUnstableRef(h) && !hoistUnpinned_) return emitStable(h, h.type);
    return h.type.kind == TypeRef::Kind::String ? emitToString(h) : emitExpr(h);
}

// Declares a temporary for each hoisted expression, in order, and renders the
// expression as that temporary from now on. Returns the temporaries' names.
std::vector<std::string> CodeGen::emitHoists(const std::vector<const Expr *> &hs) {
    std::vector<std::string> temps;
    for (const Expr *h : hs) {
        if (exprOverride_.count(h)) continue;
        std::string t = "grav_tmp" + std::to_string(throwCounter_++);
        // A non-escaping `new T(...)` temporary (trivial T) gets C stack storage
        // in place of a heap allocation; its arguments evaluate exactly where the
        // heap hoist would have run them, so evaluation order is unchanged. The
        // storage is reclaimed with the enclosing C block (trivial T needs no
        // destructor or field release).
        if (auto *ne = as<const NewExpr>(h)) {
            if (auto sit = stackTemp_.find(ne); sit != stackTemp_.end()) {
                const std::string &fq = ne->className;
                const ClassInfo *ci = reg_->cls(fq);
                std::string stor = sit->second; // copy: inner emits may clear stackTemp_
                bool hasInit = ci && ne->ctorIndex >= 0 &&
                               ne->ctorIndex < static_cast<int>(ci->ctors.size());
                line(structName(fq) + " " + stor + " = {0};");
                if (ci && !ci->slots.empty() && classCarriesVt(fq)) line(stor + ".__vt = &" + vtableInstance(fq) + ";");
                line(stor + ".__type = &" + mangle(fq) + "_typeinfo;");
                // Stack temporary: scope-managed, owner/shared fields never read.
                line("GRAV_INIT_STACK(" + stor + ");");
                for (const auto &f : collectFields(fq))
                    cur_->append(stringDefaults(stor + "." + memberCName(f.name), f.type));
                if (hasInit) {
                    std::vector<TypeRef> params;
                    for (const auto &p : ci->ctors[ne->ctorIndex]->params) params.push_back(p.type);
                    std::string args;
                    for (size_t i = 0; i < ne->args.size(); ++i)
                        args += ", " + ((i < params.size()) ? emitStable(*ne->args[i], params[i])
                                                            : emitExpr(*ne->args[i]));
                    line(ctorInitCName(fq, ne->ctorIndex) + "(&" + stor + args + ");");
                }
                line(cTy(h->type) + " " + t + " = &" + stor + ";");
                exprOverride_[h] = t;
                temps.push_back(t);
                continue;
            }
        }
        line(cTy(h->type) + " " + t + " = " + hoistValue(*h) + ";");
        exprOverride_[h] = t;
        temps.push_back(t);
    }
    return temps;
}

// Hoisted values are borrowed (fresh results sit on the release list), so the
// temporaries need no freeing.
std::vector<std::string> CodeGen::hoistTemps(const Expr *root) {
    planStackTemps(root);
    std::vector<const Expr *> hs;
    collectHoists(root, hs);
    return emitHoistsFor(hs, root && releaseFreeExpr(*root));
}

// Emits the hoists of a statement; `releaseFree` says the whole statement can
// release nothing, so the temporaries it copies from fields need no hold.
std::vector<std::string> CodeGen::emitHoistsFor(const std::vector<const Expr *> &hs, bool releaseFree) {
    bool saved = hoistUnpinned_;
    hoistUnpinned_ = releaseFree && !hs.empty();
    auto temps = emitHoists(hs);
    hoistUnpinned_ = saved;
    return temps;
}

// An assignment's target comes before its value: the target's object and
// indices, then the value. The value itself is never moved into a temporary
// (it may be a +1 reference stored as is), and neither is an array, struct or
// raw buffer the target writes into (the value's code may move the buffer).
std::vector<std::string> CodeGen::hoistAssignTemps(const Expr &target, const Expr *value) {
    planStackTemps(value);
    std::vector<const Expr *> ops, hs;
    auto refBase = [&](const Expr *b) {
        if (refKind(b->type) == RefKind::Obj || refKind(b->type) == RefKind::Iface)
            ops.push_back(b);
        else
            collectHoists(b, hs);
    };
    if (auto *ix = as<const IndexExpr>(&target)) {
        refBase(ix->base.get());
        ops.push_back(ix->index.get());
        for (const auto &m : ix->more) ops.push_back(m.get());
    } else if (auto *m = as<const MemberExpr>(&target); m && !m->optional && m->object) {
        refBase(m->object.get());
    }
    ops.push_back(value);
    orderOperands(ops, hs, /*hoistLast=*/false);
    // The assignment's own store comes after every use of the temporaries; an
    // operator[]= target is a call and must be release-free too.
    bool free = (!value || releaseFreeExpr(*value)) && releaseFreeExpr(target);
    if (auto *ix = as<const IndexExpr>(&target); ix && !ix->overloadClass.empty())
        free = free && releaseFreeOperator(ix->base->type.isNamed() ? ix->base->type.name : "",
                                           ix->overloadClass, ix->overloadMethod);
    return emitHoistsFor(hs, free);
}

// Overrides refer to a statement's temps only for that statement.
void CodeGen::endTemps(const std::vector<std::string> &temps) {
    for (auto it = exprOverride_.begin(); it != exprOverride_.end();) {
        bool mine = false;
        for (const auto &t : temps)
            if (it->second == t) mine = true;
        it = mine ? exprOverride_.erase(it) : std::next(it);
    }
}

// `render()` with the hoists in `hs` computed first, as one C expression: the
// temporaries go in a statement expression around it.
std::string CodeGen::withHoists(const std::vector<const Expr *> &hs,
                                const std::function<std::string()> &render) const {
    std::string decls;
    std::vector<const Expr *> mine;
    for (const Expr *h : hs) {
        if (exprOverride_.count(h)) continue;
        std::string t = "grav_ord" + std::to_string(orderCounter_++);
        decls += cTy(h->type) + " " + t + " = " + hoistValue(*h) + "; ";
        exprOverride_[h] = t;
        mine.push_back(h);
    }
    std::string v = render();
    for (const Expr *h : mine) exprOverride_.erase(h);
    return mine.empty() ? v : "({ " + decls + v + "; })";
}

// `e` (rendered by `render`, by default as itself) in left-to-right order, where
// it cannot be hoisted ahead of its statement: a condition, or a part that runs
// only sometimes.
std::string CodeGen::emitOrdered(const Expr &e, const std::function<std::string()> &render) const {
    std::vector<const Expr *> hs;
    collectHoists(&e, hs);
    return withHoists(hs, render ? render : [&] { return emitExpr(e); });
}

} // namespace grav
