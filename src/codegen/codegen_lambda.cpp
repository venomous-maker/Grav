// Closures and function values. A lambda is lifted to a top-level C function
// `grav_lambda_N(void* env, params...)`; its captured variables are copied into a
// heap `GravEnv_N` when the lambda is created and re-bound as locals (same names)
// at the top of the lifted body, so the body compiles exactly like any function.
#include "codegen/codegen.h"

#include "codegen/mangle.h"

namespace grav {

std::string CodeGen::fnSignature(const TypeRef &ft) const {
    std::string sig = cTy(ft.fnReturn()) + " (*)(void*";
    for (const auto &p : ft.fnParams) sig += ", " + cTy(p);
    return sig + ")";
}

void CodeGen::emitLambdas() {
    for (size_t i = 0; i < lambdas_.size(); ++i) {
        lambdas_[i]->liftId = static_cast<int>(i);
        emitLambda(*lambdas_[i], static_cast<int>(i));
    }
    if (!lambdaDecls_.empty()) lambdaDecls_ += "\n";
}

void CodeGen::emitLambda(const LambdaExpr &lam, int id) {
    resetLocalNames();
    (void)id;
    std::string n = lambdaName(lam);
    std::string fn = "grav_lambda_" + n, env = "GravEnv_" + n;
    const TypeRef &ret = lam.returnType;
    std::string params = "void* grav_envp";
    for (const auto &p : lam.params) params += ", " + cTy(p.type) + " " + p.name;
    std::string head = "static " + cTy(ret) + " " + fn + "(" + params + ")";

    // Declarations: the environment, the lifted function, and its constructor.
    if (!lam.captures.empty()) {
        // The environment is a counted object: same header as class instances, and
        // its type info releases the captured references when the count hits zero.
        lambdaDecls_ += "typedef struct " + env + " { GRAV_OBJ_HDR";
        for (const auto &c : lam.captures) lambdaDecls_ += " " + cTy(c.type) + " " + c.name + ";";
        lambdaDecls_ += " } " + env + ";\n";
        std::string rel;
        for (const auto &c : lam.captures)
            if (refKind(c.type) != RefKind::None) rel += " " + releaseOf(c.type, "e->" + c.name);
        lambdaDecls_ += "static void " + env + "__arc_fields(void* o) { " + env + "* e = (" + env +
                        "*)o; (void)e;" + rel + " }\n";
        std::string vis;
        for (const auto &c : lam.captures) {
            std::string v = visitOf(c.type, "e->" + c.name);
            if (!v.empty()) vis += " " + v;
        }
        std::string visit = "0";
        if (!vis.empty()) {
            visit = env + "__gc_visit";
            lambdaDecls_ += "static void " + visit + "(void* o) { " + env + "* e = (" + env + "*)o;" + vis + " }\n";
        }
        lambdaDecls_ += "static const GravTypeInfo " + env + "_typeinfo = { \"<closure>\", 0, 0, 0, 0, 0, 0, " +
                        env + "__arc_fields, " + visit + " };\n";
    }
    lambdaDecls_ += head + ";\n";
    if (!lam.captures.empty()) {
        std::string ps, sets;
        for (const auto &c : lam.captures) {
            ps += (ps.empty() ? "" : ", ") + cTy(c.type) + " " + c.name;
            sets += " grav_e->" + c.name + " = " + retainOf(c.type, c.name) + ";";
        }
        lambdaDecls_ += "static GravFn grav_mk_lambda_" + n + "(" + ps + ") {\n    " + env +
                        "* grav_e = (" + env + "*)grav_alloc(sizeof *grav_e);" +
                        " grav_e->__type = &" + env + "_typeinfo; GRAV_INIT_OWNED(grav_e);" + sets +
                        "\n    GravFn grav_f; grav_f.fn = (void (*)(void))" + fn +
                        "; grav_f.env = grav_e; return grav_f;\n}\n";
    }

    // The body.
    defs_ += lineDirective(lam.line);
    defs_ += "GRAV_FN" + head.substr(6) + " {\n";                 // (head starts "static")
    cur_ = &defs_;
    indent_ = 1;
    currentReturnType_ = ret;
    // The environment, and what was captured, is held by the function value the
    // caller read, which the body itself can replace (a one-shot handler storing
    // the next one in the field it was called through) or drop (a destructor it
    // sets off): then the environment would go while the body still uses it. A
    // body that may call out or overwrite a reference holds it until it returns.
    bool hold = false;
    if (lam.captures.empty()) {
        line("(void)grav_envp;");
    } else {
        line(env + "* grav_env = (" + env + "*)grav_envp;");
        for (const auto &c : lam.captures)
            line(cTy(c.type) + " " + c.name + " = grav_env->" + c.name + ";");
        // (captured numbers are copied out above: only references, and the
        // lambda's own name, still point into the environment)
        bool refs = !lam.selfName.empty();
        for (const auto &c : lam.captures) refs = refs || refKind(c.type) != RefKind::None;
        hold = refs && (lam.isArrow ? exprMayRelease(lam.exprBody.get()) : blockMayRelease(lam.body));
    }
    bool holdReg = hold && (lam.isArrow ? exprMayThrow(lam.exprBody.get()) : blockMayThrow(lam.body));
    if (hold) {
        line("grav_retain(grav_envp);");
        if (holdReg) line("grav_uw_push((void*)&grav_envp, grav_uw_obj);");
    }
    const std::string unhold = std::string(holdReg ? "grav_uw_top--; " : "") + "grav_fn_unhold(grav_envp);";
    if (!lam.selfName.empty()) // the lambda's own name: itself, borrowed (not released here)
        line("GravFn " + lam.selfName + " = (GravFn){ .fn = (void (*)(void))" + fn + ", .env = grav_envp }; (void)" +
             lam.selfName + ";");
    if (lam.isArrow) {
        volatileNames_.clear();
        cleanups_.clear();
        emitEnter("<lambda>", lam.line);
        if (trace_) emitLineMark(lam.line);
        // The body's temporaries are released before returning (the result is +1).
        std::string mark;
        if (exprMayAutorelease(lam.exprBody.get())) {
            mark = "__fn_ap" + std::to_string(poolCounter_++);
            line("size_t " + mark + " = grav_pool_top;");
        }
        auto temps = hoistTemps(lam.exprBody.get());
        if (ret.isVoid()) {
            line(emitExpr(*lam.exprBody) + ";");
            if (!mark.empty()) line("grav_pool_drain(" + mark + ");");
            if (hold) line(unhold);
            if (trace_) line("grav_leave();");
        } else if (trace_ || !mark.empty() || hold) {
            line(cTy(ret) + " grav_r = " + emitOwned(*lam.exprBody, ret) + ";");
            if (!mark.empty()) line("grav_pool_drain(" + mark + ");");
            if (hold) line(unhold);
            if (trace_) line("grav_leave();");
            line("return grav_r;");
        } else {
            line("return " + emitOwned(*lam.exprBody, ret) + ";");
        }
        endTemps(temps);
    } else {
        beginBody(lam.body);
        emitEnter("<lambda>", lam.line);
        if (hold) cleanups_.push_back({Cleanup::Code, "", nullptr, unhold, "", ""});
        ownAssignedParams(lam.body, lam.params);     // (as a function does)
        emitBlock(lam.body);
        emitBodyEndCleanups();
        if (trace_) line("grav_leave();");
    }
    indent_ = 0;
    endFunction();
}

std::string CodeGen::emitLambdaValue(const LambdaExpr &lam) const {
    const std::string &n = lambdaName(lam);
    if (lam.captures.empty())
        return "((GravFn){ (void (*)(void))grav_lambda_" + n + ", 0 })";
    std::string args;
    for (const auto &c : lam.captures) args += (args.empty() ? "" : ", ") + c.name;
    return "grav_mk_lambda_" + n + "(" + args + ")";
}

std::string CodeGen::emitFnRef(const NameExpr &e) const {
    const FunctionInfo *fi = nullptr;
    for (const auto &c : reg_->funcOverloads(e.fnRef))
        if (c.overloadIndex == e.fnRefOverload) fi = &c;
    if (!fi) return "((GravFn){ 0, 0 })";
    std::string target = funcCName(e.fnRef, e.fnRefOverload);
    std::string name = "grav_fnref_" + target;
    if (!thunks_.count(name)) {
        std::string params = "void* env", fwd;
        for (size_t i = 0; i < fi->paramTypes.size(); ++i) {
            std::string a = "a" + std::to_string(i);
            params += ", " + cTy(fi->paramTypes[i]) + " " + a;
            fwd += (i ? ", " : "") + a;
        }
        thunks_[name] = "static " + cTy(fi->returnType) + " " + name + "(" + params +
                        ") {\n    (void)env;\n    " + (fi->returnType.isVoid() ? "" : "return ") +
                        target + "(" + fwd + ");\n}\n";
    }
    return "((GravFn){ (void (*)(void))" + name + ", 0 })";
}

std::string CodeGen::emitFnCall(const CallExpr &call) const {
    const TypeRef &ft = call.callee->type;
    std::string sig = fnSignature(ft);
    auto it = fnCallers_.find(sig);
    std::string name;
    if (it != fnCallers_.end()) {
        name = it->second;
    } else {
        // Named after the signature, not the order it was first met in, so the
        // generated code elsewhere does not change when a new one appears.
        unsigned long long h = 1469598103934665603ULL;
        for (unsigned char ch : sig) h = (h ^ ch) * 1099511628211ULL;
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", h);
        name = std::string("grav_call_") + hex;
        fnCallers_[sig] = name;
        std::string params = "GravFn grav_f", fwd = "grav_f.env";
        for (size_t i = 0; i < ft.fnParams.size(); ++i) {
            std::string a = "a" + std::to_string(i);
            params += ", " + cTy(ft.fnParams[i]) + " " + a;
            fwd += ", " + a;
        }
        std::string castFn = "((" + sig + ")grav_f.fn)";
        thunks_[name] = "static inline " + cTy(ft.fnReturn()) + " " + name + "(" + params +
                        ") {\n    if (GRAV_UNLIKELY(!grav_f.fn)) grav_panic(\"call through a null function value\");\n    " +
                        (ft.fnReturn().isVoid() ? "" : "return ") + castFn + "(" + fwd + ");\n}\n";
    }
    std::string out = name + "(" + emitExpr(*call.callee);
    for (size_t i = 0; i < call.args.size(); ++i)
        out += ", " + (i < ft.fnParams.size() ? emitStable(*call.args[i], ft.fnParams[i])
                                              : emitExpr(*call.args[i]));
    return out + ")";
}

// Whether running code can release a reference that is not its own: whether it
// can let go of a function value (or the object holding one) that someone else
// is running. Only code that is plain to see qualifies as "no": arithmetic,
// reading fields, storing numbers and strings, and calling functions and
// non-virtual methods that are themselves "no". Anything else (a virtual or
// function-value call, `new`, inline C, storing a reference, an overloaded
// operator) may. Recursion is taken as "may".
bool CodeGen::exprMayRelease(const Expr *e) const {
    if (!e) return false;
    auto all = [&](const std::vector<ExprPtr> &v) {
        for (const auto &x : v) if (exprMayRelease(x.get())) return true;
        return false;
    };
    if (as<const IntLiteralExpr>(e) || as<const FloatLiteralExpr>(e) || as<const BoolLiteralExpr>(e) ||
        as<const StringLiteralExpr>(e) || as<const NullLiteralExpr>(e) || as<const NameExpr>(e) ||
        as<const SelfExpr>(e) || as<const SizeofExpr>(e) || as<const LambdaExpr>(e))
        return false;
    if (auto *c = as<const CallExpr>(e)) {
        if (c->spreadLast || all(c->args)) return true;
        if (c->kind == CallKind::Builtin) {
            if (c->targetName != "print" && c->targetName != "str") return true;
            for (const auto &x : c->args) {
                RefKind k = refKind(x->type);
                if (k != RefKind::None && k != RefKind::Str) return true;   // (toString may run)
            }
            return false;
        }
        const Block *body = nullptr;
        if (c->kind == CallKind::FreeFunction) {
            for (const auto &fi : reg_->funcOverloads(c->targetName))
                if (fi.overloadIndex == c->resolvedOverload && fi.decl) { body = &fi.decl->body; break; }
        } else if (c->kind == CallKind::StaticMethod || c->kind == CallKind::SuperMethod ||
                   (c->kind == CallKind::InstanceMethod && !c->ifaceDispatch &&
                    !reg_->isOverridden(c->ownerClass, c->methodName))) {
            const MethodInfo *mi = reg_->findMethod(c->ownerClass, c->methodName);
            if (mi && mi->decl && mi->hasBody && !mi->stub) body = &mi->decl->body;
            if (auto *m = as<const MemberExpr>(c->callee.get()); m && exprMayRelease(m->object.get())) return true;
        }
        if (!body) return true;
        if (auto it = releaseCache_.find(body); it != releaseCache_.end()) return it->second != 2;
        releaseCache_[body] = 3;                       // in progress: recursion may
        bool r = blockMayRelease(*body);
        releaseCache_[body] = r ? 1 : 2;
        return r;
    }
    if (auto *x = as<const BinaryExpr>(e))
        return !x->overloadMethod.empty() || exprMayRelease(x->left.get()) || exprMayRelease(x->right.get());
    if (auto *x = as<const UnaryExpr>(e)) return exprMayRelease(x->operand.get());
    if (auto *x = as<const TernaryExpr>(e))
        return exprMayRelease(x->cond.get()) || exprMayRelease(x->thenExpr.get()) || exprMayRelease(x->elseExpr.get());
    if (auto *x = as<const CastExpr>(e)) return exprMayRelease(x->operand.get());
    if (auto *x = as<const IsExpr>(e)) return exprMayRelease(x->operand.get());
    if (auto *x = as<const IncDecExpr>(e)) return exprMayRelease(x->target.get());
    if (auto *x = as<const IndexExpr>(e))
        return !x->overloadClass.empty() || x->isSlice || exprMayRelease(x->base.get()) || exprMayRelease(x->index.get());
    if (auto *x = as<const MemberExpr>(e))
        return !(x->kind == MemberKind::InstanceField || x->kind == MemberKind::StaticField ||
                 x->kind == MemberKind::EnumValue) || exprMayRelease(x->object.get());
    return true;   // anything else (new, inline C, await, as, ...): it may
}

bool CodeGen::blockMayRelease(const Block &body) const {
    std::function<bool(const Block &)> blk;
    std::function<bool(const Stmt *)> st = [&](const Stmt *s) -> bool {
        if (!s) return false;
        if (auto *x = as<const LetStmt>(s)) return exprMayRelease(x->init.get());
        if (auto *x = as<const AssignStmt>(s)) {
            RefKind k = refKind(x->target->type);
            return (k != RefKind::None && k != RefKind::Str) || exprMayRelease(x->target.get()) ||
                   exprMayRelease(x->value.get());
        }
        if (auto *x = as<const ReturnStmt>(s)) return exprMayRelease(x->value.get());
        if (auto *x = as<const ExprStmt>(s)) return exprMayRelease(x->expr.get());
        if (auto *b = as<const BlockStmt>(s)) return blk(b->block);
        if (auto *i = as<const IfStmt>(s)) return exprMayRelease(i->cond.get()) || blk(i->thenBlock) || st(i->elseStmt.get());
        if (auto *w = as<const WhileStmt>(s)) return exprMayRelease(w->cond.get()) || blk(w->body);
        if (auto *d = as<const DoWhileStmt>(s)) return exprMayRelease(d->cond.get()) || blk(d->body);
        if (auto *f = as<const ForStmt>(s))
            return st(f->init.get()) || exprMayRelease(f->cond.get()) || st(f->update.get()) || blk(f->body);
        if (auto *fi = as<const ForInStmt>(s)) {
            if (fi->iterKind == ForInKind::Object || fi->iterKind == ForInKind::Iterator) return true;
            return exprMayRelease(fi->lo.get()) || exprMayRelease(fi->hi.get()) || exprMayRelease(fi->step.get()) ||
                   blk(fi->body);
        }
        if (as<const BreakStmt>(s) || as<const ContinueStmt>(s)) return false;
        return true;   // switch, try, defer, throw, anything else: it may
    };
    blk = [&](const Block &b) { for (const auto &x : b.statements) if (st(x.get())) return true; return false; };
    return blk(body);
}

} // namespace grav
