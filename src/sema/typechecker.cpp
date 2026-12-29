#include "common/stack_guard.h"
#include "sema/typechecker.h"

#include <utility>
#include "sema/monomorph.h"

#include <algorithm>

namespace grav {

void TypeChecker::error(int line, int col, const std::string &msg) {
    errors_.emplace_back("type", line, col, msg);
}

void TypeChecker::warn(int line, int col, const std::string &msg) {
    warnings_.emplace_back("warning", line, col, msg);
}

void TypeChecker::pushScope() { scopes_.emplace_back(); }

void TypeChecker::popScope() {
    for (auto &[name, v] : scopes_.back()) {
        if (!v.used && !v.isParam && !v.narrowed) {
            warn(v.line, v.col, "unused variable '" + name + "'");
        }
    }
    scopes_.pop_back();
}

void TypeChecker::declareLocal(const std::string &name, const TypeRef &type,
                               bool isParam, bool isConst, int line, int col) {
    // One name per scope. A function's (or lambda's, loop's, catch's) parameters
    // share a scope with the top of its body, so a local there cannot reuse one.
    const LocalVar *prev = nullptr;
    if (auto it = scopes_.back().find(name); it != scopes_.back().end()) prev = &it->second;
    // A narrowing scope (after `if (x == null) { return }`) is part of its block.
    for (size_t i = scopes_.size() - 1; !prev && i > 0 && !narrowScopes_.empty() &&
                                        std::find(narrowScopes_.begin(), narrowScopes_.end(), i) != narrowScopes_.end();
         --i)
        if (auto it = scopes_[i - 1].find(name); it != scopes_[i - 1].end() && !it->second.narrowed) prev = &it->second;
    if (!prev && !isParam && scopes_.size() >= 2) {
        const auto &outer = scopes_[scopes_.size() - 2];
        if (auto it = outer.find(name); it != outer.end() && it->second.isParam) prev = &it->second;
    }
    if (prev) error(line, col, "'" + name + "' is already declared in this scope");
    LocalVar v;
    v.type = type;
    v.isParam = isParam;
    v.isConst = isConst;
    v.line = line;
    v.col = col;
    v.name = name;
    scopes_.back()[name] = std::move(v);
    if (recordBindings_ && name.find("__") == std::string::npos) // (not the compiler's hidden locals)
        bindings_.push_back({name, type, line, col});
}

TypeChecker::LocalVar *TypeChecker::lookupLocal(const std::string &name) {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return &found->second;
    }
    return nullptr;
}

// The result type of an arithmetic op on two numeric operands, following C-like
// promotion: any float wins (widest float bits); otherwise the wider integer,
// unsigned if either side is unsigned.
TypeRef TypeChecker::numericPromote(const TypeRef &a, const TypeRef &b) {
    if (a.kind == TypeRef::Kind::Float || b.kind == TypeRef::Kind::Float) {
        int fa = a.kind == TypeRef::Kind::Float ? a.numBits() : 0;
        int fb = b.kind == TypeRef::Kind::Float ? b.numBits() : 0;
        return TypeRef::floating(fa > fb ? fa : fb);
    }
    int bits = a.numBits() > b.numBits() ? a.numBits() : b.numBits();
    return TypeRef::integer(bits, a.isUnsigned || b.isUnsigned);
}

bool TypeChecker::isBoxable(const TypeRef &t) const {
    switch (t.kind) {
        case TypeRef::Kind::Int: case TypeRef::Kind::Float: case TypeRef::Kind::Bool:
        case TypeRef::Kind::String: case TypeRef::Kind::Null: case TypeRef::Kind::Function:
        case TypeRef::Kind::Any:
            return true;
        case TypeRef::Kind::Named:
            return reg_->isClass(t.name) || reg_->isInterface(t.name) || reg_->isEnum(t.name);
        case TypeRef::Kind::Nullable:
            return isBoxable(*t.elem);
        default:
            return false;
    }
}

bool TypeChecker::isAssignable(const TypeRef &from, const TypeRef &to) const {
    if (from.isError() || to.isError()) return true; // suppress cascades
    if (from == to) return true;
    // Anything boxable flows into `any`; getting it back out needs `as`.
    if (to.isAny()) return isBoxable(from);
    // `T?` takes null and plain T values; a `U?` only when U is exactly T.
    if (to.isNullable())
        return from.kind == TypeRef::Kind::Null || (!from.isNullable() && isAssignable(from, *to.elem));
    if (from.isNullable()) return false; // needs `!`, `??` or a null check
    // Numeric conversions follow C-like rules: any integer flows into any integer
    // or float (widening); float -> integer is narrowing and needs an explicit cast.
    if (from.isNumeric() && to.isNumeric()) {
        if (from.kind == TypeRef::Kind::Float && to.kind == TypeRef::Kind::Int) return false;
        return true;
    }
    // `null` flows into any class, interface, or pointer (reference) type.
    if (from.kind == TypeRef::Kind::Null &&
        (to.isPointer() || to.isFunction() ||
         (to.isNamed() && (reg_->isClass(to.name) || reg_->isInterface(to.name)))))
        return true;
    if (from.isNamed() && to.isNamed()) {
        if (reg_->isClass(from.name) && reg_->isClass(to.name) &&
            reg_->isSubclass(from.name, to.name))
            return true;
        if (reg_->isClass(from.name) && reg_->isInterface(to.name) &&
            reg_->classImplements(from.name, to.name))
            return true;
    }
    return false;
}

// Why a `T?` value does not fit where a T is wanted, appended to a mismatch error.
std::string TypeChecker::nullHint(const TypeRef &from, const TypeRef &to) const {
    if (from.isArray() && collectionAdder(to)) {
        if (from.isSlice())
            return " (the arguments of a variadic parameter: pass them on to another one with '...', or copy them into " +
                   aTypeName(to) + ")";
        return " (a fixed-length array: give the variable the type, as in `let xs: " + typeRefName(to) + " = [...]`)";
    }
    if (!from.isNullable() || to.isNullable() || !isAssignable(*from.elem, to)) return "";
    return " (it may be null: use 'x!', 'x ?" "? fallback', or check 'x != null' first)";
}

// The same hint for a call no overload takes, about an argument that is a fixed array
// (or a variadic parameter) where some overload has a collection.
std::string TypeChecker::listHint(const std::vector<CallCandidate> &cands, const std::vector<ExprPtr> &args,
                                  const std::vector<TypeRef> &argTypes) const {
    for (size_t i = 0; i < argTypes.size(); ++i)
        if (argTypes[i].isArray() && argShape(args[i].get()) != ArgShape::List) // (a literal has no variable to give it)
            for (const CallCandidate &c : cands)
                if (c.takes && collectionAdder(c.param(i))) return nullHint(argTypes[i], c.param(i));
    return "";
}

// For a member used on a `T?`.
std::string TypeChecker::maybeNullHint(const TypeRef &t) const {
    if (!t.isNullable()) return "";
    return " (it may be null: use 'x!', 'x ?" "? fallback', or check 'x != null' first)";
}

bool TypeChecker::checkAccess(Access a, const std::string &definingClass) const {
    switch (a) {
        case Access::Public: return true;
        case Access::Private: return currentClass_ == definingClass;
        case Access::Protected:
            return !currentClass_.empty() &&
                   reg_->isSubclass(currentClass_, definingClass);
    }
    return true;
}

const std::vector<GravError> &TypeChecker::check(Program &program,
                                                 const Registry &reg) {
    reg_ = &reg;
    program_ = &program;
    for (auto &declPtr : program.decls) {
        Decl *d = declPtr.get();
        if (auto *fn = as<FunctionDecl>(d)) {
            checkFunction(*fn);
        } else if (auto *cls = as<ClassDecl>(d)) {
            checkStaticFields(*cls);
            checkClass(*cls);
        } else if (auto *t = as<TestDecl>(d)) {
            // A test is checked like a parameterless void function.
            currentClass_.clear();
            currentFunction_.clear();
            currentNs_ = Registry::namespaceOf(t->fqName);
            currentReturn_ = TypeRef::prim(TypeRef::Kind::Void);
            inConstructor_ = false; inStatic_ = false; inAsync_ = true;
            pushScope();
            checkBlock(t->body);
            popScope();
            inAsync_ = false;
        } else if (auto *g = as<GlobalVarDecl>(d)) {
            checkGlobal(*g);
        }
        // interfaces have no bodies to check
    }
    auto byLoc = [](const GravError &a, const GravError &b) {
        if (a.line() != b.line()) return a.line() < b.line();
        return a.col() < b.col();
    };
    std::sort(errors_.begin(), errors_.end(), byLoc);
    std::sort(warnings_.begin(), warnings_.end(), byLoc);
    return errors_;
}

void TypeChecker::checkGlobal(GlobalVarDecl &g) {
    currentClass_.clear();
    currentFunction_.clear();
    currentNs_ = Registry::namespaceOf(g.fqName);
    inConstructor_ = false; inStatic_ = true; inAsync_ = false;
    const GlobalInfo *gi = reg_->global(g.fqName);
    TypeRef declared = gi ? gi->type : g.declaredType;
    g.resolvedType = declared;
    pushScope();
    TypeRef initT = checkExprExpect(*g.init, declared);     // (so `[1, 2]` can build an Array, `{...}` a map)
    popScope();
    if (!isAssignable(initT, declared))
        error(g.init->line, g.init->col, "cannot initialize global '" + g.name +
                                             "' of type " + typeRefName(declared) +
                                             " with a value of type " + typeRefName(initT));
}

void TypeChecker::checkStaticFields(ClassDecl &cls) {
    currentClass_ = cls.fqName;
    currentFunction_.clear();
    currentNs_ = Registry::namespaceOf(cls.fqName);
    inConstructor_ = false; inStatic_ = true; inAsync_ = false;
    for (auto &sf : cls.staticFields) {
        currentNs_ = sf.ns.empty() ? Registry::namespaceOf(cls.fqName) : sf.ns;   // (a trait's: its own)
        const GlobalInfo *gi = reg_->global(cls.fqName + "." + sf.name);
        TypeRef declared = gi ? gi->type : sf.type;
        pushScope();
        TypeRef initT = checkExprExpect(*sf.init, declared);
        popScope();
        if (!isAssignable(initT, declared))
            error(sf.init->line, sf.init->col, "cannot initialize static field '" +
                                                   sf.name + "' of type " + typeRefName(declared) +
                                                   " with a value of type " + typeRefName(initT));
    }
}

void TypeChecker::declareParams(const std::vector<Param> &params, int line, int col) {
    // A variadic parameter is bound as a slice (runtime-length sequence).
    for (const auto &p : params)
        declareLocal(p.name, p.variadic ? TypeRef::array(p.type, -1) : p.type, true, false, line, col);
}

void TypeChecker::checkFunction(FunctionDecl &fn) {
    currentClass_.clear();
    currentFunction_ = fn.fqName;
    currentNs_ = Registry::namespaceOf(fn.fqName);
    currentReturn_ = fn.returnType;
    currentReturnsSelf_ = false;
    inConstructor_ = false;
    inStatic_ = false;
    inAsync_ = fn.isAsync;
    checkDefaults(fn.params);
    pushScope();
    declareParams(fn.params, fn.line, fn.col);
    checkBlock(fn.body);
    popScope();
    inAsync_ = false;
    checkFallthrough(fn.body, fn.returnType, fn.line, fn.col, "function '" + fn.fqName + "'");
}

void TypeChecker::checkClass(ClassDecl &cls) {
    currentClass_ = cls.fqName;
    currentFunction_.clear();
    currentNs_ = Registry::namespaceOf(cls.fqName);
    inAsync_ = false; // methods are not async in core v0.2

    currentReturnsSelf_ = false;
    auto checkCtor = [&](ConstructorDecl &ctor) {
        inConstructor_ = true;
        inStatic_ = false;
        currentReturn_ = TypeRef::prim(TypeRef::Kind::Void);
        checkDefaults(ctor.params);
        pushScope();
        declareParams(ctor.params, ctor.line, ctor.col);
        checkBlock(ctor.body);
        popScope();
    };
    if (cls.constructor.present) checkCtor(cls.constructor);
    for (auto &x : cls.extraCtors) checkCtor(x);

    if (cls.destructor.present) {
        inConstructor_ = false;
        inStatic_ = false;
        currentReturn_ = TypeRef::prim(TypeRef::Kind::Void);
        pushScope();
        checkBlock(cls.destructor.body);
        popScope();
    }

    for (auto &m : cls.methods) {
        if (!m.hasBody) continue;
        currentNs_ = m.ns.empty() ? Registry::namespaceOf(cls.fqName) : m.ns;     // (a trait's: its own)
        inConstructor_ = false;
        inStatic_ = m.isStatic;
        currentReturn_ = m.returnType;
        currentReturnsSelf_ = m.returnsSelf;
        currentInferScope_ = m.inferScope;
        checkDefaults(m.params);
        if (m.stub) continue;            // (a library instance's method nothing uses: see LazyPlan)
        pushScope();
        declareParams(m.params, m.line, m.col);
        checkBlock(m.body);
        popScope();
        currentInferScope_.clear();
        currentReturnsSelf_ = false;
        checkFallthrough(m.body, m.returnType, m.line, m.col,
                         (propertyOf(m.name).empty() ? "method '" : "property '") + cls.fqName + "." +
                             memberDisplayName(m.name) + "'");
    }
}

void TypeChecker::checkBlock(Block &block) {
    pushScope();
    int narrowings = 0;
    for (size_t si = 0; si < block.statements.size(); ++si) {
        auto &s = block.statements[si];
        // `a[i]++` as a statement is `a[i] += 1`, which also works through
        // operator[] / operator[]= and on fields of an element.
        if (auto *es = as<ExprStmt>(s.get()))
            if (auto *id = as<IncDecExpr>(es->expr.get())) {
                const Expr *root = id->target.get();
                while (auto *m = as<const MemberExpr>(root)) root = m->object.get();
                auto *top = as<MemberExpr>(id->target.get());
                if (as<const IndexExpr>(root) || (top && isPropertyTarget(*top))) {
                    auto as = std::make_unique<AssignStmt>();
                    as->line = s->line;
                    as->col = s->col;
                    as->isCompound = true;
                    as->compoundOp = id->isIncrement ? BinaryOp::Add : BinaryOp::Sub;
                    auto one = std::make_unique<IntLiteralExpr>();
                    one->value = 1;
                    one->raw = "1";
                    one->line = id->line;
                    one->col = id->col;
                    as->value = std::move(one);
                    as->target = std::move(id->target);
                    s = std::move(as);
                }
            }
        stmtAtBlockLevel_ = true;
        checkStmt(*s);
        if (matchReplacement_) s = std::move(matchReplacement_);
        if (narrowAfterGuard(*s, block, si)) narrowings++;
    }
    while (narrowings-- > 0) popNarrowing();
    popScope();
}

void TypeChecker::checkStmt(Stmt &stmt) {
    stackCheck("type", 0, 0);
    bool blockLevel = std::exchange(stmtAtBlockLevel_, false);
    if (auto *s = as<LetStmt>(&stmt)) return checkLet(*s);
    if (auto *s = as<AssignStmt>(&stmt)) {
        assignAtBlockLevel_ = blockLevel;
        return checkAssign(*s);
    }
    if (auto *s = as<ReturnStmt>(&stmt)) return checkReturn(*s);
    if (auto *s = as<IfStmt>(&stmt)) return checkIf(*s);
    if (auto *s = as<WhileStmt>(&stmt)) return checkWhile(*s);
    if (auto *s = as<DoWhileStmt>(&stmt)) return checkDoWhile(*s);
    if (auto *s = as<ForStmt>(&stmt)) return checkFor(*s);
    if (auto *s = as<ForInStmt>(&stmt)) return checkForIn(*s);
    if (auto *s = as<SwitchStmt>(&stmt)) return checkSwitch(*s);
    if (auto *s = as<ThrowStmt>(&stmt)) return checkThrow(*s);
    if (auto *s = as<TryStmt>(&stmt)) return checkTry(*s);
    if (auto *s = as<DeferStmt>(&stmt)) return checkDefer(*s);
    if (auto *s = as<BlockStmt>(&stmt)) {
        if (s->ns.empty()) return checkBlock(s->block);
        std::string saved = currentNs_;
        currentNs_ = s->ns;
        checkBlock(s->block);
        currentNs_ = saved;
        return;
    }
    if (as<BreakStmt>(&stmt) || as<ContinueStmt>(&stmt)) {
        if (loopDepth_ == 0) {
            error(stmt.line, stmt.col, "'break'/'continue' is only valid inside a loop");
            return;
        }
        auto *br = as<BreakStmt>(&stmt);
        const std::string &label = br ? br->label : static_cast<ContinueStmt &>(stmt).label;
        if (!label.empty() && std::find(loopLabels_.end() - loopDepth_, loopLabels_.end(), label) == loopLabels_.end())
            error(stmt.line, stmt.col, "there is no enclosing loop labeled '" + label + "'");
        return;
    }
    if (auto *s = as<ExprStmt>(&stmt)) {
        checkExpr(*s->expr);
        return;
    }
}

void TypeChecker::requireBool(Expr &cond, const char *ctx) {
    TypeRef t = checkExpr(cond);
    if (!t.isError() && t.kind != TypeRef::Kind::Bool)
        error(cond.line, cond.col,
              std::string(ctx) + " must be a bool, but got " + typeRefName(t));
}


// Loops nest with their labels; a label may not repeat an enclosing one.
void TypeChecker::enterLoop(const std::string &label, int line, int col) {
    if (!label.empty() && std::find(loopLabels_.end() - loopDepth_, loopLabels_.end(), label) != loopLabels_.end())
        error(line, col, "an enclosing loop is already labeled '" + label + "'");
    loopLabels_.push_back(label);
    loopDepth_++;
}

void TypeChecker::leaveLoop() {
    loopLabels_.pop_back();
    loopDepth_--;
}

void TypeChecker::checkWhile(WhileStmt &s) {
    requireBool(*s.cond, "a 'while' condition");
    enterLoop(s.label, s.line, s.col);
    checkBlock(s.body);
    leaveLoop();
}

void TypeChecker::checkDoWhile(DoWhileStmt &s) {
    enterLoop(s.label, s.line, s.col);
    checkBlock(s.body);
    leaveLoop();
    requireBool(*s.cond, "a 'do/while' condition");
}

void TypeChecker::checkFor(ForStmt &s) {
    pushScope(); // the initializer's scope spans the whole loop
    if (s.init) { checkStmt(*s.init); if (matchReplacement_) s.init = std::move(matchReplacement_); }
    if (s.cond) requireBool(*s.cond, "a 'for' condition");
    if (s.update) { checkStmt(*s.update); if (matchReplacement_) s.update = std::move(matchReplacement_); }
    enterLoop(s.label, s.line, s.col);
    checkBlock(s.body);
    leaveLoop();
    popScope();
}

void TypeChecker::checkThrow(ThrowStmt &s) {
    TypeRef t = checkExpr(*s.value);
    if (!t.isError() && !(t.isNamed() && reg_->isClass(t.name)))
        error(s.value->line, s.value->col,
              "can only throw a class instance, but got " + typeRefName(t));
}

void TypeChecker::checkTry(TryStmt &s) {
    checkBlock(s.tryBlock);
    std::vector<std::string> seen; // a later clause for a subclass of an earlier one never runs
    for (auto &c : s.catches) {
        bool ok = true;
        TypeRef ct = reg_->resolveCanonical(c.type, currentNs_, ok);
        if (!ok || !(ct.isNamed() && reg_->isClass(ct.name))) {
            error(c.line, c.col, "'catch' type must be a class, but got " + typeRefName(c.type));
            ct = TypeRef::prim(TypeRef::Kind::Error);
        } else {
            for (const auto &prev : seen)
                if (reg_->isSubclass(ct.name, prev))
                    error(c.line, c.col, "this 'catch (" + ct.name + ")' is unreachable: an earlier "
                                         "clause already catches '" + prev + "'");
            seen.push_back(ct.name);
        }
        c.type = ct;
        pushScope();
        declareLocal(c.var, ct, true, false, c.line, c.col);
        checkBlock(c.block);
        popScope();
    }
    if (s.hasFinally) checkBlock(s.finallyBlock);
}

void TypeChecker::checkSwitch(SwitchStmt &s) {
    TypeRef subj = checkExpr(*s.subject);
    if (const ClassDecl *base = dataEnumOf(subj)) return lowerDataEnumMatch(s, subj, *base);
    bool ok = subj.kind == TypeRef::Kind::Int ||
              subj.kind == TypeRef::Kind::String ||
              (subj.isNamed() && reg_->isEnum(subj.name));
    if (!subj.isError() && !ok)
        error(s.subject->line, s.subject->col,
              "switch/match subject must be int, string, or enum, got " +
                  typeRefName(subj));
    for (auto &c : s.cases) {
        for (size_t i = 0; i < c.values.size(); ++i) {
            auto &v = c.values[i];
            TypeRef vt = checkExpr(*v);
            if (!vt.isError() && !subj.isError() && vt != subj && !(vt.isNumeric() && subj.isNumeric()))
                error(v->line, v->col, "case value type " + typeRefName(vt) +
                                           " does not match subject type " +
                                           typeRefName(subj));
            if (i < c.rangeHi.size() && c.rangeHi[i]) {
                TypeRef ht = checkExpr(*c.rangeHi[i]);
                bool ordered = subj.isNumeric() || subj.kind == TypeRef::Kind::String;
                if (!subj.isError() && !ordered)
                    error(v->line, v->col, "a range case needs a number or string subject, got " + typeRefName(subj));
                else if (!ht.isError() && ht != vt && !(ht.isNumeric() && vt.isNumeric()))
                    error(c.rangeHi[i]->line, c.rangeHi[i]->col, "the range ends must have the same type");
            }
        }
        if (c.guard) requireBool(*c.guard, "a case guard");
        checkBlock(c.body);
    }
    if (s.hasDefault) checkBlock(s.defaultBody);
    // On an enum: each member handled once, and (without a default) all of them.
    if (subj.isNamed() && reg_->isEnum(subj.name)) {
        std::vector<std::string> seen;
        for (auto &c : s.cases)
            for (auto &v : c.values)
                if (auto *m = as<MemberExpr>(v.get()); m && m->kind == MemberKind::EnumValue && !c.guard) {
                    if (std::find(seen.begin(), seen.end(), m->member) != seen.end())
                        error(v->line, v->col, "'" + m->member + "' is already handled by an earlier case");
                    seen.push_back(m->member);
                }
        std::string missing;
        if (const EnumInfo *ei = reg_->en(subj.name); ei && !s.hasDefault)
            for (const auto &mem : ei->members)
                if (std::find(seen.begin(), seen.end(), mem) == seen.end()) missing += (missing.empty() ? "" : ", ") + mem;
        if (!missing.empty() && !s.isExpr)
            warn(s.line, s.col, "switch on " + subj.name + " does not handle " + missing +
                                    " (add the cases or a default)");
        if (!missing.empty() && s.isExpr)
            error(s.line, s.col, "this match has no value for " + missing + "; add the cases or a default");
        if (missing.empty() && !s.hasDefault && s.isExpr) unreachableDefault(s); // every member covered
    } else if (s.isExpr && !s.hasDefault && !subj.isError()) {
        error(s.line, s.col, "a match on " + aTypeName(subj) + " needs a default case to have a value");
    }
}

// The default of a match expression that already covers every enum member.
void TypeChecker::unreachableDefault(SwitchStmt &s) {
    auto callee = std::make_unique<NameExpr>();
    callee->name = "panic";
    auto msg = std::make_unique<StringLiteralExpr>();
    msg->value = "no case of the match applies";
    auto call = std::make_unique<CallExpr>();
    call->callee = std::move(callee);
    call->args.push_back(std::move(msg));
    for (Expr *e : {static_cast<Expr *>(call.get()), call->callee.get(), call->args[0].get()}) {
        e->line = s.line;
        e->col = s.col;
    }
    auto st = std::make_unique<ExprStmt>();
    st->line = s.line;
    st->col = s.col;
    st->expr = std::move(call);
    s.defaultBody.statements.push_back(std::move(st));
    s.hasDefault = true;
    checkBlock(s.defaultBody);
}

void TypeChecker::checkLet(LetStmt &s) {
    if (auto *lam = as<LambdaExpr>(s.init.get()); lam && lam->selfName.empty() && lambdaMentions(*lam, s.name))
        lam->selfName = s.name; // a lambda that calls itself
    if (s.hasDeclaredType) {
        bool ok = true;
        TypeRef c = reg_->resolveCanonical(s.declaredType, currentNs_, ok);
        if (!ok) {
            error(s.line, s.col, reg_->typeProblem(s.declaredType, currentNs_));
            s.declaredType = TypeRef::prim(TypeRef::Kind::Error);
        } else {
            s.declaredType = c;
        }
    }
    auto *boundLam = as<LambdaExpr>(s.init.get());
    bool lamDefaults = false;
    if (boundLam)
        for (const auto &p : boundLam->params) lamDefaults = lamDefaults || p.defaultValue;
    const LambdaExpr *savedBound = std::exchange(lambdaBound_, lamDefaults ? boundLam : nullptr);
    TypeRef initType = s.hasDeclaredType ? checkExprExpect(*s.init, s.declaredType)
                                         : checkExpr(*s.init);
    lambdaBound_ = savedBound;
    // An inline C expression adopts the declared type of the binding it feeds.
    bool isCBlock = as<CBlockExpr>(s.init.get()) != nullptr;
    if (isCBlock && s.hasDeclaredType && !s.declaredType.isError()) {
        s.init->type = s.declaredType;
        initType = s.declaredType;
    }
    if (s.hasDeclaredType) {
        if (!isAssignable(initType, s.declaredType)) {
            error(s.init->line, s.init->col,
                  "cannot initialize '" + s.name + "' of type " +
                      typeRefName(s.declaredType) + " with a value of type " +
                      typeRefName(initType) + nullHint(initType, s.declaredType));
        }
        s.resolvedType = s.declaredType;
    } else {
        if (isCBlock) {
            error(s.init->line, s.init->col,
                  "an inline C expression needs a type: write `let " + s.name +
                      ": T = %{ ... %}` or `%{ ... %} as T`");
            s.resolvedType = TypeRef::prim(TypeRef::Kind::Error);
        } else if (initType.isVoid()) {
            error(s.init->line, s.init->col,
                  "cannot infer the type of '" + s.name + "' from a void value");
            s.resolvedType = TypeRef::prim(TypeRef::Kind::Error);
        } else {
            s.resolvedType = initType;
        }
    }
    declareLocal(s.name, s.resolvedType, false, s.isConst, s.line, s.col);
    if (s.quietUnused) lookupLocal(s.name)->used = true;
    if (lamDefaults && initType.isFunction() && initType.fnParams.size() == boundLam->params.size()) {
        std::vector<Param> ps = boundLam->params; // (with their resolved types, for the defaults' check)
        for (size_t i = 0; i < ps.size(); ++i) ps[i].type = initType.fnParams[i];
        // A default is evaluated where the call is, like a function's: it can use
        // constants, globals and functions, not the variables of this block.
        bool usesLocal = false;
        for (const auto &p : ps) {
            if (!p.defaultValue || usesLocal) continue;
            Block tmp;
            auto st = std::make_unique<ExprStmt>();
            st->expr = cloneExpression(p.defaultValue.get());
            tmp.statements.push_back(std::move(st));
            visitBlockExprs(tmp, [&](Expr &x) {
                auto *n = as<NameExpr>(&x);
                LocalVar *lv = n && !usesLocal ? lookupLocal(n->name) : nullptr;
                if (!lv) return;
                lv->used = true;
                usesLocal = true;
                error(x.line, x.col, "the default value of '" + p.name + "' uses the local variable '" + n->name +
                                         "': a default can use constants, globals and functions, not a block's variables");
            });
        }
        if (!usesLocal) checkDefaults(ps);
        lookupLocal(s.name)->withDefaults = boundLam;
        ++namesWithDefaults_;
    }
}

// Whether a value of type `t` is, or holds, a counted reference.
bool TypeChecker::holdsRefs(const TypeRef &t) const {
    if (t.kind == TypeRef::Kind::String || t.isFunction() || t.isAny()) return true;
    if ((t.isArray() || t.isNullable()) && t.elem) return holdsRefs(*t.elem);
    return t.isNamed() && (reg_->isClass(t.name) || reg_->isInterface(t.name) || reg_->structHoldsRefs(t.name));
}

void TypeChecker::checkAssign(AssignStmt &s) {
    bool blockLevel = std::exchange(assignAtBlockLevel_, false);
    if (auto *n = namesWithDefaults_ ? as<NameExpr>(s.target.get()) : nullptr)
        if (LocalVar *lv = lookupLocal(n->name); lv && lv->withDefaults) {
            lv->used = true;
            error(s.line, s.col, "'" + n->name + "' is a function with default values: it cannot be assigned again "
                                 "(its calls leave arguments out); declare another");
            checkExpr(*s.value);
            return;
        }
    if (blockLevel && rewriteElementStore(s)) return;
    if (auto *mem = as<MemberExpr>(s.target.get()); mem && tryPropertyWrite(s, *mem, blockLevel)) return;
    if (auto *lam = as<LambdaExpr>(s.value.get()))
        if (auto *n = as<NameExpr>(s.target.get()); n && !s.isCompound && lam->selfName.empty() &&
                                                                lambdaMentions(*lam, n->name))
            lam->selfName = n->name; // `fib = fn(...) { ... fib(...) ... }`
    // `obj[k] = value` on a class with `operator[]=` calls `op_index_set(k, value)`.
    if (auto *ix = as<IndexExpr>(s.target.get())) {
        TypeRef bt = checkExpr(*ix->base);
        if (bt.isNamed() && reg_->isClass(bt.name)) { checkIndexAssign(s, *ix, bt); return; }
    }
    // `xs[0] = v` (or `xs[0].name = v` on a struct) through a variadic parameter: the
    // elements are the caller's, lent without a reference of their own, so storing one
    // that is counted would release what the caller still holds.
    std::vector<Expr *> holders; // what the target is inside of, innermost first
    for (Expr *t = s.target.get(); t;) {
        auto *m = as<MemberExpr>(t);
        auto *ix = as<IndexExpr>(t);
        if (!m && !ix) break;
        Expr *in = m ? m->object.get() : ix->base.get();
        auto *n = as<NameExpr>(in);
        LocalVar *lv = ix && n ? lookupLocal(n->name) : nullptr;
        if (!lv || !lv->type.isSlice()) { holders.push_back(in); t = in; continue; }
        // (a place reached through an object or a pointer is that object's own)
        bool lent = true;
        for (Expr *h : holders) {
            TypeRef ht = checkExpr(*h);
            if (!ht.isArray() && !(ht.isNamed() && reg_->isStruct(ht.name))) lent = false;
        }
        if (lent && holdsRefs(checkExpr(*s.target))) {
            error(s.line, s.col, "cannot assign to an element of the variadic parameter '" + n->name + "' (" +
                                     typeRefName(*lv->type.elem) + "): it belongs to the caller; copy it into a variable first");
            return;
        }
        break;
    }
    // `x op= v` on a class value (operator+ and friends): rewrite to `x = x op v`.
    if (s.isCompound) {
        TypeRef tt = checkExpr(*s.target);
        if (tt.isNamed() && reg_->isClass(tt.name)) {
            ExprPtr copy = cloneExpression(s.target.get());
            Expr *read = copy.get();
            auto bin = std::make_unique<BinaryExpr>();
            bin->line = s.value->line;
            bin->col = s.value->col;
            bin->op = s.compoundOp;
            bin->left = std::move(copy);
            bin->right = std::move(s.value);
            s.value = std::move(bin);
            s.isCompound = false;
            s.readBack = read;
        }
    }
    // A lambda assigned to a typed variable/field takes its parameter types from it.
    TypeRef valueType;
    auto *call = as<CallExpr>(s.value.get());
    auto *callee = call ? as<NameExpr>(call->callee.get()) : nullptr;
    bool mapLiteral = callee && callee->name == "mapOf" && call->typeArgs.empty();   // `meta = {"a": 1}`
    if (as<LambdaExpr>(s.value.get()) || as<NewExpr>(s.value.get()) ||
        (!s.isCompound && (as<IntLiteralExpr>(s.value.get()) ||
                           as<ArrayLiteralExpr>(s.value.get()) || mapLiteral))) {   // (`xs = [1, 2]` builds an Array)
        TypeRef tt = checkExpr(*s.target);
        valueType = checkExprExpect(*s.value, tt);
    } else {
        valueType = checkExpr(*s.value);
    }

    // `*p = value` — write through a pointer.
    if (as<DerefExpr>(s.target.get())) {
        TypeRef targetType = checkExpr(*s.target); // validates the pointer, sets type
        if (targetType.isError()) return;
        if (s.isCompound)
            checkCompound(s, targetType, valueType);
        else if (!isAssignable(valueType, targetType))
            error(s.value->line, s.value->col,
                  "cannot assign a value of type " + typeRefName(valueType) +
                      " through a pointer to " + typeRefName(targetType));
        return;
    }

    // `a[i] = value` — write through an array/pointer element.
    if (as<IndexExpr>(s.target.get())) {
        TypeRef targetType = checkExpr(*s.target); // validates indexability, sets type
        if (targetType.isError()) return;
        if (static_cast<IndexExpr *>(s.target.get())->base->type.kind == TypeRef::Kind::String) {
            error(s.line, s.col, "strings are immutable: build a new one instead (Str.replace, + or StringBuilder)");
            return;
        }
        if (s.isCompound)
            checkCompound(s, targetType, valueType);
        else if (!isAssignable(valueType, targetType))
            error(s.value->line, s.value->col,
                  "cannot assign a value of type " + typeRefName(valueType) +
                      " to an element of type " + typeRefName(targetType));
        return;
    }

    // Resolve the target as an lvalue.
    if (auto *name = as<NameExpr>(s.target.get())) {
        LocalVar *local = lookupLocal(name->name);
        if (!local) {
            // Maybe a (mutable) module-level global.
            std::string gfq = reg_->resolveGlobal(name->name, currentNs_);
            if (!gfq.empty()) {
                const GlobalInfo *gi = reg_->global(gfq);
                name->resolvedGlobal = gi->cName;
                name->type = gi->type;
                if (gi->isConst)
                    error(name->line, name->col, "cannot assign to constant '" + name->name + "'");
                if (s.isCompound) checkCompound(s, gi->type, valueType);
                else if (!isAssignable(valueType, gi->type))
                    error(s.value->line, s.value->col,
                          "cannot assign a value of type " + typeRefName(valueType) +
                              " to '" + name->name + "' of type " + typeRefName(gi->type));
                return;
            }
            error(name->line, name->col,
                  "assignment to undeclared variable '" + name->name + "'");
            return;
        }
        name->type = local->type;
        if (local->isConst) {
            error(name->line, name->col,
                  "cannot assign to constant '" + name->name + "'");
        }
        if (isCapturedHere(name->name))
            error(name->line, name->col,
                  "cannot assign to captured variable '" + name->name +
                      "' inside a lambda (it is called as a function, has its address taken, or has no type to share it by; use an object field)");
        if (s.isCompound) {
            checkCompound(s, local->type, valueType);
        } else if (!isAssignable(valueType, local->type)) {
            error(s.value->line, s.value->col,
                  "cannot assign a value of type " + typeRefName(valueType) +
                      " to '" + name->name + "' of type " + typeRefName(local->type) +
                      nullHint(valueType, local->type));
        }
        return;
    }

    if (auto *mem = as<MemberExpr>(s.target.get())) {
        // Static field assignment: `Class.field = value`, or `super.field` for the parent's.
        auto chain = flattenNames(mem);
        std::string clsFq;
        if (chain && chain->size() >= 2 && lookupLocal((*chain)[0]) == nullptr) {
            std::string prefix;
            for (size_t i = 0; i + 1 < chain->size(); ++i)
                prefix += (i ? "." : "") + (*chain)[i];
            clsFq = reg_->resolveType(prefix, currentNs_);
        } else if (as<SuperExpr>(mem->object.get())) {
            if (const ClassInfo *ci = currentClass_.empty() ? nullptr : reg_->cls(currentClass_))
                clsFq = ci->baseClass;
            chain = std::vector<std::string>{"super", mem->member};
        }
        if (!clsFq.empty()) {
            if (reg_->isClass(clsFq)) {
                if (const GlobalInfo *gi = reg_->findStaticField(clsFq, chain->back())) {
                    mem->kind = MemberKind::StaticField;
                    mem->qualified = gi->cName;
                    mem->type = gi->type;
                    if (gi->isConst)
                        error(mem->line, mem->col, "cannot assign to constant static field '" +
                                                       chain->back() + "'");
                    if (!checkAccess(gi->access, gi->ownerClass))
                        error(mem->line, mem->col, "static field '" + chain->back() + "' is " +
                                                       accessName(gi->access));
                    if (s.isCompound) checkCompound(s, gi->type, valueType);
                    else if (!isAssignable(valueType, gi->type))
                        error(s.value->line, s.value->col,
                              "cannot assign a value of type " + typeRefName(valueType) +
                                  " to static field '" + chain->back() + "' of type " +
                                  typeRefName(gi->type));
                    return;
                }
            }
        }
        TypeRef objType = checkExpr(*mem->object);
        if (objType.isNamed() && reg_->isStruct(objType.name)) {
            const FieldInfo *f = reg_->findStructField(objType.name, mem->member);
            if (!f) {
                error(mem->line, mem->col, "struct '" + objType.name +
                                               "' has no field '" + mem->member + "'");
                return;
            }
            mem->kind = MemberKind::InstanceField;
            mem->ownerClass = f->definingClass;
            mem->type = f->type;
            if (s.isCompound)
                checkCompound(s, f->type, valueType);
            else if (!isAssignable(valueType, f->type))
                error(s.value->line, s.value->col,
                      "cannot assign a value of type " + typeRefName(valueType) +
                          " to field '" + mem->member + "' of type " +
                          typeRefName(f->type));
            return;
        }
        if (!objType.isNamed() || !reg_->isClass(objType.name)) {
            if (!objType.isError())
                error(mem->line, mem->col, "cannot assign to a member of type " +
                                               typeRefName(objType));
            return;
        }
        const FieldInfo *f = reg_->findField(objType.name, mem->member);
        if (!f) {
            error(mem->line, mem->col, "type '" + objType.name +
                                           "' has no field '" + mem->member + "'");
            return;
        }
        mem->kind = MemberKind::InstanceField;
        mem->ownerClass = f->definingClass;
        mem->type = f->type;
        if (!checkAccess(f->access, f->definingClass)) {
            error(mem->line, mem->col, "field '" + mem->member + "' is " +
                                           accessName(f->access) + " in '" +
                                           f->definingClass + "'");
        }
        if (f->isReadonly && !(inConstructor_ && currentClass_ == f->definingClass)) {
            error(mem->line, mem->col, "cannot assign to readonly field '" +
                                           mem->member + "' outside its constructor");
        }
        if (s.isCompound) {
            checkCompound(s, f->type, valueType);
        } else if (!isAssignable(valueType, f->type)) {
            error(s.value->line, s.value->col,
                  "cannot assign a value of type " + typeRefName(valueType) +
                      " to field '" + mem->member + "' of type " + typeRefName(f->type) +
                      nullHint(valueType, f->type));
        }
        return;
    }

    error(s.line, s.col, "invalid assignment target");
}

// `x <op>= y` is valid when `x <op> y` is well-typed and assignable back to x.
// That means numeric (matching int/float; `%` int-only) or `string += string`.
void TypeChecker::checkCompound(const AssignStmt &s, const TypeRef &targetType,
                                const TypeRef &valueType) {
    if (targetType.isError() || valueType.isError()) return;
    const char *sym = binaryOpSymbol(s.compoundOp);
    if (s.compoundOp == BinaryOp::Add && targetType.kind == TypeRef::Kind::String &&
        valueType.kind == TypeRef::Kind::String)
        return; // string concatenation in place
    if (!targetType.isNumeric() || !valueType.isNumeric()) {
        error(s.line, s.col, std::string("operator '") + sym +
                                 "=' requires numeric operands, but got " +
                                 typeRefName(targetType) + " and " + typeRefName(valueType));
        return;
    }
    // Mixed widths are fine as long as the result fits the target's kind
    // (`int += byte`, `double += int`); float into an integer needs a cast.
    if (targetType != valueType && !isAssignable(valueType, targetType)) {
        error(s.line, s.col, std::string("operator '") + sym +
                                 "=' needs an explicit cast: " +
                                 typeRefName(targetType) + " and " + typeRefName(valueType));
        return;
    }
}

void TypeChecker::checkReturn(ReturnStmt &s) {
    if (inDefer_) error(s.line, s.col, "'return' is not allowed inside a 'defer' block");
    if (inferringReturn_) {
        inferredReturns_.push_back(s.value ? checkExpr(*s.value) : TypeRef::prim(TypeRef::Kind::Void));
        return;
    }
    if (s.value) {
        TypeRef vt = checkExprExpect(*s.value, currentReturn_);
        if (currentReturn_.isVoid()) {
            error(s.line, s.col, "cannot return a value from a void function");
        } else if (!isAssignable(vt, currentReturn_)) {
            error(s.value->line, s.value->col, "return type mismatch: expected " +
                                                   typeRefName(currentReturn_) +
                                                   ", got " + typeRefName(vt) + nullHint(vt, currentReturn_));
        } else if (currentReturnsSelf_ && !isSelfValue(*s.value) &&
                   !as<const NullLiteralExpr>(s.value.get())) {
            // Callers type the result as their receiver's class, which only `self`
            // (or what a Self method returns for it) is sure to be.
            error(s.value->line, s.value->col, "a method returning Self must return self, null, or the result of "
                                               "a Self method called on self");
        }
    } else if (!currentReturn_.isVoid()) {
        error(s.line, s.col, "expected a return value of type " +
                                 typeRefName(currentReturn_));
    }
}

bool TypeChecker::isSelfValue(const Expr &e) const {
    if (as<const SelfExpr>(&e)) return true;
    if (auto *t = as<const TernaryExpr>(&e)) {
        auto ok = [&](const Expr *x) { return x && (isSelfValue(*x) || as<const NullLiteralExpr>(x)); };
        return ok(t->thenExpr.get()) && ok(t->elseExpr.get()) &&
               (isSelfValue(*t->thenExpr) || isSelfValue(*t->elseExpr));
    }
    auto *c = as<const CallExpr>(&e);
    if (!c || c->ifaceDispatch) return false;
    if (c->kind == CallKind::SuperMethod) {
        const MethodInfo *mi = reg_->findMethod(c->ownerClass, c->methodName);
        return mi && mi->returnsSelf;
    }
    if (c->kind != CallKind::InstanceMethod) return false;
    auto *mem = as<const MemberExpr>(c->callee.get());
    if (!mem || mem->optional) return false;
    const MethodInfo *mi = reg_->findMethod(c->ownerClass, c->methodName);
    return mi && mi->returnsSelf && isSelfValue(*mem->object);
}

} // namespace grav
