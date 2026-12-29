#include "codegen/codegen.h"

#include "codegen/mangle.h"

#include <optional>

namespace grav {

namespace {
// The top-level arguments of the C text `raw` when it is exactly one call to `fn`
// (string and character literals, and nested brackets, are skipped over).
std::optional<std::vector<std::string>> callArgs(const std::string &raw, const std::string &fn) {
    if (raw.size() < fn.size() + 2 || raw.compare(0, fn.size() + 1, fn + "(") != 0 || raw.back() != ')')
        return std::nullopt;
    auto trim = [](std::string x) {
        size_t a = x.find_first_not_of(' '), b = x.find_last_not_of(' ');
        return a == std::string::npos ? std::string() : x.substr(a, b - a + 1);
    };
    std::vector<std::string> args;
    std::string cur;
    int depth = 0;
    char quote = 0;
    for (size_t i = fn.size(); i < raw.size(); ++i) {
        char c = raw[i];
        if (quote) {
            cur += c;
            if (c == '\\' && i + 1 < raw.size()) cur += raw[++i];
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') { quote = c; cur += c; continue; }
        if (c == '(' || c == '[' || c == '{') {
            if (depth++ > 0) cur += c;
            continue;
        }
        if (c == ')' || c == ']' || c == '}') {
            if (--depth == 0) {
                if (i + 1 != raw.size()) return std::nullopt;   // the call is only part of `raw`
                args.push_back(trim(cur));
                return args;
            }
            cur += c;
            continue;
        }
        if (c == ',' && depth == 1) { args.push_back(trim(cur)); cur.clear(); continue; }
        cur += c;
    }
    return std::nullopt;
}
std::string joinArgs(const std::vector<std::string> &args, size_t from) {
    std::string out;
    for (size_t i = from; i < args.size(); ++i) out += (i > from ? ", " : "") + args[i];
    return out;
}
} // namespace

// The value a `return` hands back: +1 for the caller, except the receiver of a
// method that returns it borrowed (see returnsSelfBorrowed).
std::string CodeGen::returnValue(const Expr &value) const {
    if (curMethodBorrowsSelf_) return emitAs(value, currentReturnType_);
    return emitOwned(value, currentReturnType_);
}

std::string CodeGen::movableReturnLocal(const Expr &value) const {
    // A borrowed-self method returns a borrowed reference (no +1 to move).
    if (curMethodBorrowsSelf_) return "";
    auto *n = as<const NameExpr>(&value);
    if (!n || !n->resolvedGlobal.empty()) return "";
    // The move nulls the local (`x = 0`) so its scope-end release becomes a
    // no-op. That is only valid when the local is a plain pointer whose release
    // is null-guarded: an object (grav_release) or a string (grav_str_release).
    // Interface/closure/any/value locals are C structs — `x = 0` would not even
    // compile — so they still retain on return.
    RefKind rk = refKind(value.type);
    if (rk != RefKind::Obj && rk != RefKind::Str && rk != RefKind::Task) return "";
    // Nulling the local must not be observable: no deferred/finally/try handler
    // can run on the way out and read it.
    for (const auto &c : cleanups_)
        if (c.kind == Cleanup::Defer || c.kind == Cleanup::Finally || c.kind == Cleanup::Try)
            return "";
    // The local must be an owning reference (it holds the +1 we hand over). A
    // duplicate name (shadowing) is ambiguous for a by-name null — leave it.
    int owning = 0;
    for (const auto &c : cleanups_)
        if (c.kind == Cleanup::Code && c.owningVar == n->name) owning++;
        else if (c.kind == Cleanup::Code && c.borrowedVar == n->name) return "";
    return owning == 1 ? n->name : "";
}

void CodeGen::line(const std::string &text) {
    if (text.empty()) return; // (a cleanup with nothing to do)
    // Every C line of a statement maps to its .grav line, so multi-line
    // expansions (temporaries, trace marks) do not drift.
    if (lines_ && curSrcLine_ > 0) cur_->append(lineDirective(curSrcLine_));
    cur_->append(static_cast<size_t>(indent_) * 4, ' ');
    cur_->append(text);
    cur_->push_back('\n');
}

std::string CodeGen::lineDirective(int combinedLine) const {
    if (!lines_ || combinedLine <= 0) return "";
    SourceMapEntry o = origin(combinedLine);
    if (o.file == "<unknown>") return "";
    return "#line " + std::to_string(o.line) + " \"" + escapeC(o.file) + "\"\n";
}

void CodeGen::endFunction() {
    curSrcLine_ = 0;
    defs_ += "}\n";
    if (lines_) defs_ += std::string(kLineReset) + "\n";
    defs_ += "\n";
}

void CodeGen::emitLineMark(int combinedLine) {
    if (combinedLine <= 0) return;
    line("GRAV_LINE(" + std::to_string(origin(combinedLine).line) + ");");
}

std::string CodeGen::emitDescribe(const std::string &objExpr, const TypeRef &type) const {
    if (!type.isNamed()) return "";
    // Prefer describe() (type-prefixed message), then message().
    const MethodInfo *mi = reg_->findMethod(type.name, "describe");
    if (!mi) mi = reg_->findMethod(type.name, "message");
    if (!mi || mi->isStatic || !mi->paramTypes.empty() ||
        mi->returnType.kind != TypeRef::Kind::String)
        return "";
    // Dispatch virtually so the dynamic type's override is used (e.g. a base-typed
    // `e` still reports its real subclass message).
    std::string slotOwner = type.name;
    if (const ClassInfo *ci = reg_->cls(type.name))
        for (const auto &s : ci->slots)
            if (s.name == mi->name) { slotOwner = s.slotOwner; break; }
    std::string disp = "((" + vtableType(slotOwner) + "*)((" + structName(slotOwner) + "*)(" + objExpr +
                       "))->__vt)->" + memberCName(mi->name);
    if (!reg_->isOverridden(slotOwner, mi->name))           // (vtables keep only overridden slots)
        disp = methodCName(reg_->findMethodImpl(slotOwner, mi->name), mi->name);
    return disp + "((" + structName(slotOwner) + "*)(" + objExpr + "))";
}

// `obj.__markThrown(site)` for a thrown Exception (a call, without its `;`), or "" when
// the thrown type has no such method (a class outside the Exception family).
std::string CodeGen::emitThrownAt(const std::string &objExpr, const TypeRef &type,
                                  const std::string &site) const {
    if (!type.isNamed()) return "";
    const MethodInfo *mi = reg_->findMethod(type.name, "__markThrown");
    if (!mi || mi->isStatic || mi->paramTypes.size() != 1 ||
        mi->paramTypes[0].kind != TypeRef::Kind::String)
        return "";
    std::string slotOwner = type.name;
    if (const ClassInfo *ci = reg_->cls(type.name))
        for (const auto &s : ci->slots)
            if (s.name == mi->name) { slotOwner = s.slotOwner; break; }
    std::string disp = "((" + vtableType(slotOwner) + "*)((" + structName(slotOwner) + "*)(" + objExpr +
                       "))->__vt)->" + memberCName(mi->name);
    if (!reg_->isOverridden(slotOwner, mi->name))
        disp = methodCName(reg_->findMethodImpl(slotOwner, mi->name), mi->name);
    return disp + "((" + structName(slotOwner) + "*)(" + objExpr + "), " + site + ")";
}

void CodeGen::emitStmt(const Stmt &stmt) {
    // Record the current source line in the active frame for stack traces (only
    // where the statement can call out; pure computation never shows in a trace).
    if (stmt.line > 0) curSrcLine_ = stmt.line;
    if (trace_ && stmtMayCall(stmt)) emitLineMark(stmt.line);
    if (auto *s = as<const LetStmt>(&stmt)) {
        auto temps = hoistTemps(s->init.get());
        // Written inside a `try` and read after a longjmp: must be volatile.
        const TypeRef &t = s->resolvedType;
        bool vol = volatileNames_.count(s->name) && !t.isArray() &&
                   !(t.isNamed() && (reg_->isStruct(t.name) || reg_->isInterface(t.name))) &&
                   !t.isBinary();
        bool stkTrivial = stackPromote_.count(s) != 0;
        bool stkDispose = stackDispose_.count(s) != 0;
        if (stkTrivial || stkDispose) {
            // A non-escaping `new T(...)`: give it C stack storage instead of a
            // heap allocation (see refEscapes). A trivial T (no references, no
            // destructor) needs no scope-end work; otherwise the storage is
            // disposed with grav_free_obj (destructor + field release, no free).
            auto *ne = static_cast<const NewExpr *>(s->init.get());
            const std::string &fq = ne->className;
            const ClassInfo *ci = reg_->cls(fq);
            std::string S = structName(fq);
            std::string stor = "__stk" + std::to_string(stackCounter_++);
            bool hasInit = ci && ne->ctorIndex >= 0 && ne->ctorIndex < static_cast<int>(ci->ctors.size());
            line(S + " " + stor + " = {0};");
            if (ci && !ci->slots.empty() && classCarriesVt(fq)) line(stor + ".__vt = &" + vtableInstance(fq) + ";");
            line(stor + ".__type = &" + mangle(fq) + "_typeinfo;");
            // A stack object is scope-managed (disposed by grav_free_obj, never by
            // grav_release), so its owner/shared fields are never read — leave them
            // zero (from `= {0}`) rather than pay grav_my_tid() per creation.
            line("GRAV_INIT_STACK(" + stor + ");");
            // String fields start empty (never null), exactly as grav_zalloc +
            // _new would set them before the constructor runs.
            for (const auto &f : collectFields(fq))
                cur_->append(stringDefaults(stor + "." + memberCName(f.name), f.type));
            line(cTy(t) + (vol ? " volatile " : " ") + s->name + " = &" + stor + ";");
            if (hasInit) {
                std::string args = ctorArgs(ne->args, chosenCtor(*ne), ne->spreadLast);
                if (!args.empty()) args = ", " + args;
                // A throwing constructor releases the fields it set (no free).
                if (stkDispose) line("grav_uw_push((void*)&" + s->name + ", grav_uw_stack_unbuilt);");
                line(ctorInitCName(fq, ne->ctorIndex) + "(&" + stor + args + ");");
                if (stkDispose) line("grav_uw_top--;");
            }
            if (stkDispose) {
                // Dispose at scope end (and on a later throw): no deallocation.
                bool reg = restOfBlockMayThrow(*s);
                if (reg) line("grav_uw_push((void*)&" + s->name + ", grav_uw_stack);");
                cleanups_.push_back({Cleanup::Code, "", nullptr,
                                     std::string(reg ? "grav_uw_top--; " : "") +
                                         "grav_free_obj((void*)" + s->name + ");"});
            }
            endTemps(temps);
            return;
        }
        if (refKind(t) != RefKind::None && !vol && borrowsHidden(*s)) {
            line(cTy(t) + " " + s->name + " = " + emitExpr(*s->init) + ";");
            cleanups_.push_back({Cleanup::Code, "", nullptr, "", "", "", s->name});
            endTemps(temps);
            return;
        }
        if (refKind(t) != RefKind::None) {
            // An owning local: +1 now, released when its scope ends.
            line(cTy(t) + (vol ? " volatile " : " ") + s->name + " = " + emitOwned(*s->init, t) + ";");
            bool reg = restOfBlockMayThrow(*s);
            if (reg) line(unwindPush(t, s->name));
            cleanups_.push_back({Cleanup::Code, "", nullptr, ownedRelease(t, s->name, reg), "", s->name});
            endTemps(temps);
            return;
        }
        line(cTy(t) + (vol ? " volatile " : " ") + s->name + " = " + emitAs(*s->init, t) + ";");
        endTemps(temps);
        return;
    }
    if (auto *s = as<const AssignStmt>(&stmt)) {
        // `obj[k] op= v` (rewritten to obj[k] = obj[k] op v): evaluate obj and
        // the indices once, for both the read and the write.
        std::vector<const Expr *> once;
        std::vector<std::pair<const Expr *, const Expr *>> pairs; // (target part, read-back part)
        if (s->readBack) {
            if (auto *ix = as<const IndexExpr>(s->target.get())) {
                auto *rb = static_cast<const IndexExpr *>(s->readBack);
                pairs = {{ix->base.get(), rb->base.get()}, {ix->index.get(), rb->index.get()}};
                for (size_t i = 0; i < ix->more.size() && i < rb->more.size(); ++i)
                    pairs.push_back({ix->more[i].get(), rb->more[i].get()});
            } else if (auto *m = as<const MemberExpr>(s->target.get());
                       m && m->kind == MemberKind::InstanceField) {
                pairs = {{m->object.get(), static_cast<const MemberExpr *>(s->readBack)->object.get()}};
            }
        }
        if (!pairs.empty()) {
            line("{");
            indent_++;
            for (auto &[w, r] : pairs) {
                std::string t = "__ix" + std::to_string(throwCounter_++);
                line(cTy(w->type) + " " + t + " = " + emitStable(*w, w->type) + ";");
                exprOverride_[w] = t;
                exprOverride_[r] = t;
                once.push_back(w);
                once.push_back(r);
            }
        }
        // (a compound assignment's target parts are already fixed above)
        auto temps = pairs.empty() ? hoistAssignTemps(*s->target, s->value.get()) : hoistTemps(s->value.get());
        line(emitAssign(*s) + ";");
        endTemps(temps);
        if (!once.empty()) {
            for (const Expr *x : once) exprOverride_.erase(x);
            indent_--;
            line("}");
        }
        return;
    }
    if (auto *s = as<const ReturnStmt>(&stmt)) {
        bool cleanups = !fnPoolMark_.empty(); // try/finally/defer/a drain to run on the way out?
        for (const auto &c : cleanups_)
            if (c.kind == Cleanup::Try || c.kind == Cleanup::Finally || c.kind == Cleanup::Defer ||
                c.kind == Cleanup::Code)
                cleanups = true;
        auto temps = s->value ? hoistTemps(s->value.get()) : std::vector<std::string>{};
        if (!temps.empty()) cleanups = true; // evaluate into a temp while the hoisted ones are live
        if (s->value) {
            // Evaluate into a temp *before* unwinding/leaving the frame, so a throw
            // in the return expression still has this frame on the trace and
            // finally/defer code runs after the value is computed. Simple returns
            // stay direct (`return f(x);` keeps tail calls possible).
            if (cleanups || (trace_ && exprMayCall(s->value.get()))) {
                // Move-on-return: returning a bare owning local transfers its +1
                // to the caller instead of retaining it here and releasing it in
                // the unwind below. Nulling the local makes that release a no-op.
                std::string moved = movableReturnLocal(*s->value);
                std::string rt = "__ret" + std::to_string(throwCounter_++);
                line(cTy(currentReturnType_) + " " + rt + " = " +
                     (moved.empty() ? returnValue(*s->value)
                                    : emitAs(*s->value, currentReturnType_)) +
                     ";");
                if (!moved.empty()) line(moved + " = 0;");
                endTemps(temps);
                emitUnwind(false);
                if (!fnPoolMark_.empty()) line("grav_pool_drain(" + fnPoolMark_ + ");");
                if (trace_) line("grav_leave();");
                line("return " + rt + ";");
            } else {
                if (trace_) line("grav_leave();");
                line("return " + returnValue(*s->value) + ";");
            }
        } else {
            emitUnwind(false);
            if (!fnPoolMark_.empty()) line("grav_pool_drain(" + fnPoolMark_ + ");");
            if (trace_) line("grav_leave();");
            line("return;");
        }
        return;
    }
    if (auto *s = as<const ExprStmt>(&stmt)) {
        auto temps = hoistTemps(s->expr.get());
        line(emitExpr(*s->expr) + ";");
        endTemps(temps);
        return;
    }
    if (auto *s = as<const BlockStmt>(&stmt)) {
        if (s->arena) { emitArena(*s); return; }
        emitBraced(s->block);
        return;
    }
    if (auto *s = as<const IfStmt>(&stmt)) {
        emitIf(*s);
        return;
    }
    // A loop whose condition or body can create temporaries releases them at
    // the start of every iteration (loopMarks_; what a `continue` left behind
    // too) and after the loop (what a `break` left), not only when it ends.
    auto loopMark = [&](bool needed) {
        if (!needed) { loopMarks_.push_back(""); return; }
        std::string m = "__lp" + std::to_string(poolCounter_++);
        line("size_t " + m + " = grav_pool_top;");
        loopMarks_.push_back(m);
    };
    auto loopEnd = [&]() {
        if (!loopMarks_.back().empty()) line("grav_pool_drain(" + loopMarks_.back() + ");");
        loopMarks_.pop_back();
    };
    if (auto *s = as<const WhileStmt>(&stmt)) {
        loopMark(exprMayAutorelease(s->cond.get()) || exitSkipsDrain(s->body, false, true));
        std::string id = pushLoopLabel(s->label);
        line("while (" + emitOrdered(*s->cond) + ") {");
        emitLoopBody(s->body, s->label);
        line("}");
        popLoopLabel(id);
        loopEnd();
        return;
    }
    if (auto *s = as<const DoWhileStmt>(&stmt)) {
        loopMark(exprMayAutorelease(s->cond.get()) || exitSkipsDrain(s->body, false, true));
        std::string id = pushLoopLabel(s->label);
        line("do {");
        emitLoopBody(s->body, s->label);
        line("} while (" + emitOrdered(*s->cond) + ");");
        popLoopLabel(id);
        loopEnd();
        return;
    }
    if (auto *s = as<const ForStmt>(&stmt)) {
        loopMark(exprMayAutorelease(s->cond.get()) || (s->update && stmtNeedsDrain(*s->update)) ||
                 exitSkipsDrain(s->body, false, true));
        std::string init = inlineSimple(s->init.get());
        std::string cond = s->cond ? emitOrdered(*s->cond) : "";
        std::string upd = inlineSimple(s->update.get());
        std::string id = pushLoopLabel(s->label);
        line("for (" + init + "; " + cond + "; " + upd + ") {");
        emitLoopBody(s->body, s->label);
        line("}");
        popLoopLabel(id);
        loopEnd();
        return;
    }
    if (auto *s = as<const SwitchStmt>(&stmt)) {
        std::string tmp = "__sw" + std::to_string(switchCounter_++);
        bool isStr = s->subject->type.kind == TypeRef::Kind::String;
        line("{");
        indent_++;
        auto subjectTemps = hoistTemps(s->subject.get());
        line(cTy(s->subject->type) + " " + tmp + " = " + emitExpr(*s->subject) + ";");
        endTemps(subjectTemps);
        bool first = true;
        for (const auto &c : s->cases) {
            std::string cond;
            for (size_t i = 0; i < c.values.size(); ++i) {
                if (i) cond += " || ";
                std::string v = emitExpr(*c.values[i]);
                if (i < c.rangeHi.size() && c.rangeHi[i]) { // `case lo..hi:`
                    std::string hi = emitExpr(*c.rangeHi[i]);
                    cond += isStr ? "(strcmp(" + tmp + ", " + v + ") >= 0 && strcmp(" + tmp + ", " + hi + ") " +
                                        (c.rangeInclusive[i] ? "<=" : "<") + " 0)"
                                  : "(" + tmp + " >= " + v + " && " + tmp + (c.rangeInclusive[i] ? " <= " : " < ") +
                                        hi + ")";
                    continue;
                }
                cond += isStr ? ("grav_streq(" + tmp + ", " + v + ")")
                              : ("(" + tmp + " == " + v + ")");
            }
            if (c.guard) cond = "(" + cond + ") && (" + emitOrdered(*c.guard) + ")";
            line((first ? "if (" : "} else if (") + cond + ") {");
            first = false;
            indent_++; emitBlock(c.body); indent_--;
        }
        if (s->hasDefault) {
            line(first ? "{" : "} else {");
            indent_++; emitBlock(s->defaultBody); indent_--;
            line("}");
        } else if (!first) {
            line("}");
        }
        indent_--;
        line("}");
        return;
    }
    if (auto *s = as<const ForInStmt>(&stmt)) {
        emitForIn(*s);
        return;
    }
    if (auto *s = as<const ThrowStmt>(&stmt)) {
        const TypeRef &vt = s->value->type;
        const std::string &ty = vt.name;
        // Hoist the value into a temp so describe() isn't evaluated twice.
        std::string tmp = "__exc" + std::to_string(throwCounter_++);
        // The in-flight exception owns the object (and keeps it: handlers borrow it).
        auto temps = hoistTemps(s->value.get());
        line(cTy(vt) + " " + tmp + " = " + emitOwned(*s->value, vt) + ";");
        endTemps(temps);
        // Where it is thrown: kept on an Exception (thrownAt()) and, for an uncaught one in
        // a release build (no stack trace), printed by the runtime. A store, not per call.
        {
            SourceMapEntry at = origin(stmt.line);
            std::string site = "\"" + escapeC(at.file + ":" + std::to_string(at.line)) + "\"";
            std::string mark = emitThrownAt(tmp, vt, site);
            if (!mark.empty()) line(mark + ";");
            line("grav_throw_site = " + site + ";");
        }
        std::string msg = emitDescribe(tmp, vt);
        std::string mt = "__excm" + std::to_string(throwCounter_++);
        line("const char* " + mt + " = " + (msg.empty() ? "0" : msg) + ";");
        // The scopes between here and the nearest `try` end with the throw:
        // release their locals now (the thrown object is already held).
        for (size_t i = cleanups_.size(); i-- > 0;) {
            if (cleanups_[i].kind == Cleanup::Try) break;
            if (cleanups_[i].kind == Cleanup::Code) line(cleanups_[i].code);
        }
        line("grav_throw((void*)(" + tmp + "), &" + mangle(ty) + "_typeinfo, " + mt + ");");
        return;
    }
    if (auto *s = as<const TryStmt>(&stmt)) {
        emitTry(*s);
        return;
    }
    // Leaving a loop early first unwinds any try/finally/defer inside it.
    if (auto *b = as<const BreakStmt>(&stmt)) {
        if (!b->label.empty()) {
            std::string id = loopLabelId(b->label);
            emitUnwind(true, id);
            line("goto " + id + "_done;");
            return;
        }
        emitUnwind(true);
        line("break;");
        return;
    }
    if (auto *c = as<const ContinueStmt>(&stmt)) {
        if (!c->label.empty()) {
            std::string id = loopLabelId(c->label);
            emitUnwind(true, id);
            line("goto " + id + "_next;");
            return;
        }
        emitUnwind(true);
        line("continue;");
        return;
    }
}

void CodeGen::emitIf(const IfStmt &s) {
    line("if (" + emitOrdered(*s.cond) + ") {");
    indent_++; emitBlock(s.thenBlock); indent_--;
    // Walk the else-chain so that `else if` flattens to a single C clause and a
    // block `else` is emitted directly (no redundant inner braces).
    const Stmt *e = s.elseStmt.get();
    while (e) {
        if (auto *elif = as<const IfStmt>(e)) {
            line("} else if (" + emitOrdered(*elif->cond) + ") {");
            indent_++; emitBlock(elif->thenBlock); indent_--;
            e = elif->elseStmt.get();
        } else if (auto *blk = as<const BlockStmt>(e)) {
            line("} else {");
            indent_++; emitBlock(blk->block); indent_--;
            e = nullptr;
        } else {
            line("} else {");
            indent_++; emitStmt(*e); indent_--;
            e = nullptr;
        }
    }
    line("}");
}

void CodeGen::emitBraced(const Block &block) {
    line("{");
    indent_++;
    emitBlock(block);
    indent_--;
    line("}");
}

std::string CodeGen::inlineSimple(const Stmt *s) const {
    if (!s) return "";
    if (auto *l = as<const LetStmt>(s))
        return cTy(l->resolvedType) + " " + l->name + " = " + emitAs(*l->init, l->resolvedType);
    if (auto *a = as<const AssignStmt>(s))
        return emitAssign(*a);
    if (auto *e = as<const ExprStmt>(s))
        return emitExpr(*e->expr);
    return "";
}

// `s = s + ...` or `s = "${s}..."`: when the new string starts with the slot's own
// string, append the rest to it as `s += ...` does (in place when the slot holds
// the only reference). Only for a slot that names the same place however often
// it is evaluated (a variable, or a chain of fields from a variable or `self`),
// and only when the generated call's first piece is that slot itself: when a
// later operand could change it, the slot is read into a temporary first (left
// to right), and the call no longer starts with it. "" when it does not apply.
std::string CodeGen::emitSelfAppend(const AssignStmt &s) const {
    if (s.isCompound || s.target->type.kind != TypeRef::Kind::String) return "";
    if (s.value->type.kind != TypeRef::Kind::String || !isRefProducer(*s.value)) return "";
    std::function<bool(const Expr *)> place = [&](const Expr *e) -> bool {
        if (as<const NameExpr>(e) || as<const SelfExpr>(e)) return true;
        if (auto *m = as<const MemberExpr>(e))
            return !m->optional && !isWeakField(*m) &&
                   (m->kind == MemberKind::StaticField ||
                    (m->kind == MemberKind::InstanceField && m->object && place(m->object.get())));
        return false;
    };
    if (!place(s.target.get())) return "";
    if (!exprOverride_.empty() && exprOverride_.count(s.value.get())) return "";   // hoisted whole
    std::string t = emitExpr(*s.target);
    std::string raw = emitStringExpr(*s.value);
    std::string slot = "{ const char** __slot = &(" + t + "); ";
    if (auto a = callArgs(raw, "grav_fmt"); a && a->size() >= 2 && (*a)[1] == t && (*a)[0].rfind("\"%s", 0) == 0)
        return slot + "grav_str_appendf(__slot, \"" + (*a)[0].substr(3) + (a->size() > 2 ? ", " + joinArgs(*a, 2) : "") +
               "); }";
    if (auto a = callArgs(raw, "grav_concatn"); a && a->size() >= 3 && (*a)[1] == t)
        return slot + "grav_str_appendn(__slot, " + std::to_string(std::stoi((*a)[0]) - 1) + ", " + joinArgs(*a, 2) + "); }";
    if (auto a = callArgs(raw, "grav_str_concat"); a && a->size() == 2 && (*a)[0] == t)
        return slot + "grav_str_appendn(__slot, 1, " + (*a)[1] + "); }";
    return "";
}

// Renders an assignment (plain or compound) without a trailing ';'. `string +=`
// has no C equivalent, so it lowers to an explicit concat re-assignment.
std::string CodeGen::emitAssign(const AssignStmt &s) const {
    // Reference-typed stores keep the counts right (see codegen_arc.cpp).
    if (!s.isCompound && refKind(s.target->type) != RefKind::None) {
        const TypeRef &tt = s.target->type;
        const Expr *tgt = s.target.get();
        if (std::string app = emitSelfAppend(s); !app.empty()) return app;
        if (auto *n = as<const NameExpr>(tgt)) {
            std::string v = n->resolvedGlobal.empty() ? n->name : n->resolvedGlobal;
            return "{ " + cTy(tt) + " __new = " + emitOwned(*s.value, tt) + "; " + cTy(tt) + " __old = " + v +
                   "; " + v + " = __new; " + releaseOf(tt, "__old") + " }";
        }
        if (auto *m = as<const MemberExpr>(tgt); m && isWeakField(*m)) {
            // A weak slot counts the target weakly: it never keeps it alive.
            std::string slot = "(" + emitExpr(*m->object) + ")->" + memberCName(m->member);
            return "{ " + cTy(tt) + "* __slot = &(" + slot + "); " + cTy(tt) + " __new = " + emitAs(*s.value, tt) +
                   "; grav_weak_retain((void*)__new); void* __old = (void*)*__slot; *__slot = __new; grav_weak_release(__old); }";
        }
        // Fields of objects and of value structs, and fixed-array elements, own
        // their references (value copies retain theirs).
        if (as<const MemberExpr>(tgt)) return storeOwned(emitExpr(*tgt), tt, *s.value);
        if (auto *ix = as<const IndexExpr>(tgt); ix && ix->overloadClass.empty()) {
            if (ix->base->type.isArray()) return storeOwned(emitExpr(*tgt), tt, *s.value);
            // A raw buffer slot (T*): containers manage these themselves with
            // __retain/__release, so the store is a move: a fresh result is
            // handed over, a borrowed value is stored as is.
            const Expr *saved = ownedRoot_;
            if (isRefProducer(*s.value)) ownedRoot_ = s.value.get();
            std::string out = emitExpr(*tgt) + " = " + emitAs(*s.value, tt);
            ownedRoot_ = saved;
            return out;
        }
        if (as<const DerefExpr>(tgt)) return emitExpr(*tgt) + " = " + emitOwned(*s.value, tt);
    }
    // `obj[k] = v` on a class with `operator[]=` calls its op_index_set(k, v).
    if (auto *ix = as<const IndexExpr>(s.target.get()); ix && !ix->overloadClass.empty()) {
        std::vector<TypeRef> params;
        if (const MethodInfo *mi = reg_->findMethod(ix->overloadClass, ix->overloadMethod))
            params = mi->paramTypes;
        std::vector<const Expr *> keys{ix->index.get()};
        for (const auto &m : ix->more) keys.push_back(m.get());
        // Held for the call unless operator[]= can release nothing.
        bool borrowed = releaseFreeOperator(ix->base->type.isNamed() ? ix->base->type.name : "",
                                            ix->overloadClass, ix->overloadMethod);
        auto stable = [&](const Expr &x, const TypeRef &t) { return borrowed ? emitAs(x, t) : emitStable(x, t); };
        std::string args;
        for (size_t i = 0; i < keys.size(); ++i)
            args += (i ? ", " : "") + (i < params.size() ? stable(*keys[i], params[i]) : emitExpr(*keys[i]));
        args += ", " + (params.size() == keys.size() + 1 ? stable(*s.value, params.back()) : emitExpr(*s.value));
        return methodCall(stable(*ix->base, ix->base->type), ix->base->type, ix->overloadMethod, args);
    }
    std::string target = emitExpr(*s.target);
    if (!s.isCompound)
        return target + " = " + emitAs(*s.value, s.target->type);
    if (s.compoundOp == BinaryOp::Add &&
        s.target->type.kind == TypeRef::Kind::String) {
        // `s += x`: x is appended to the string, in its own block when the slot
        // holds the only reference to it (see grav_str_append_n), else into a new
        // string that replaces the old one. An interpolation or a `+` chain is
        // appended piece by piece, without becoming a string of its own first.
        // (The slot is read after x is evaluated, as before.)
        std::string slot = "{ const char** __slot = &(" + target + "); ";
        if (s.value->type.kind == TypeRef::Kind::String && isRefProducer(*s.value)) {
            std::string raw = emitStringExpr(*s.value);
            if (auto a = callArgs(raw, "grav_fmt")) return slot + "grav_str_appendf(__slot, " + joinArgs(*a, 0) + "); }";
            if (auto a = callArgs(raw, "grav_concatn")) return slot + "grav_str_appendn(__slot, " + joinArgs(*a, 0) + "); }";
            if (auto a = callArgs(raw, "grav_str_concat"))
                return slot + "grav_str_appendn(__slot, 2, " + joinArgs(*a, 0) + "); }";
        }
        return slot + "grav_str_append(__slot, " + emitToString(*s.value) + "); }";
    }
    if (s.compoundOp == BinaryOp::Mod && s.target->type.kind == TypeRef::Kind::Float) {
        std::string ty = cTy(s.target->type);
        return "{ " + ty + "* __slot = &(" + target + "); *__slot = (" + ty + ")fmod((double)*__slot, (double)(" +
               emitExpr(*s.value) + ")); }";
    }
    if ((s.compoundOp == BinaryOp::Div || s.compoundOp == BinaryOp::Mod) &&
        s.target->type.kind == TypeRef::Kind::Int && s.value->type.kind == TypeRef::Kind::Int)
        return checkedDivisionAssign(s.compoundOp, s.target->type, target, emitExpr(*s.value), *s.value);
    return target + " " + binaryOpSymbol(s.compoundOp) + "= " + emitExpr(*s.value);
}

// `arena { ... }`: objects created on this thread while the block runs come from
// a scoped region (see grav_arena_enter). The region is closed on every way out:
// falling off the end, return/break/continue (a cleanup, like an owned local's
// release) and a throw (an unwind entry). Closing frees the memory of whatever
// already died; an object that is still referenced keeps its part of the region
// until it dies too, so nothing that escapes the block is freed under it.
void CodeGen::emitArena(const BlockStmt &s) {
    usesArenas_ = true;
    std::string v = "__arena" + std::to_string(throwCounter_++);
    line("{");
    indent_++;
    line("GravArena* " + v + " = grav_arena_enter();");
    line("grav_uw_push((void*)" + v + ", grav_uw_arena);");
    std::string close = "grav_uw_top--; grav_arena_exit(" + v + ");";
    cleanups_.push_back({Cleanup::Code, "", nullptr, close, "", ""});
    emitBraced(s.block);
    cleanups_.pop_back();
    line(close);   // (unreachable after a return/break, which closed it already)
    indent_--;
    line("}");
}

} // namespace grav
