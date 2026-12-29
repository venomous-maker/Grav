// Structured control flow: blocks with `defer`, loops, `for … in`, try/catch/
// finally, and the unwinding that `return`/`break`/`continue` perform through
// them. Also the setjmp-safety (volatile) and line-mark analyses.
#include "codegen/codegen.h"

#include "codegen/mangle.h"

namespace grav {

namespace {

bool isTerminator(const Stmt &s) {
    return as<const ReturnStmt>(&s) || as<const BreakStmt>(&s) ||
           as<const ContinueStmt>(&s) || as<const ThrowStmt>(&s);
}

// Constant value of an integer literal, including the parser's `0 - n` form of
// a negative literal.
bool constInt(const Expr *e, long long &out) {
    if (auto *lit = as<const IntLiteralExpr>(e)) { out = lit->value; return true; }
    if (auto *b = as<const BinaryExpr>(e); b && b->op == BinaryOp::Sub) {
        long long l, r;
        if (constInt(b->left.get(), l) && constInt(b->right.get(), r)) { out = l - r; return true; }
    }
    return false;
}

// An expression C can evaluate repeatedly without side effects or cost.
bool isSimpleLvalue(const Expr &e) {
    if (as<const NameExpr>(&e) || as<const SelfExpr>(&e)) return true;
    if (auto *m = as<const MemberExpr>(&e))
        return !m->optional && m->object && isSimpleLvalue(*m->object);
    return false;
}

} // namespace

void CodeGen::emitBlock(const Block &block) {
    size_t base = cleanups_.size();
    cleanups_.push_back({Cleanup::Scope, "", nullptr});
    bool fellOff = true;
    const Block *outerBlock = curBlock_;
    size_t outerStmt = curStmt_;
    curBlock_ = &block;
    curStmt_ = 0;
    for (const auto &s : block.statements) {
        curBlock_ = &block; // nested blocks emitted by the previous statement moved it
        curStmt_ = static_cast<size_t>(&s - block.statements.data());
        if (auto *d = as<const DeferStmt>(s.get())) {
            cleanups_.push_back({Cleanup::Defer, "", &d->body});
            continue;
        }
        bool drain = stmtNeedsDrain(*s);
        std::string mark;
        if (drain) {
            mark = "__ap" + std::to_string(poolCounter_++);
            line("size_t " + mark + " = grav_pool_top;");
        }
        emitStmt(*s);
        fellOff = !isTerminator(*s);
        // The statement's call results are released here (a `return`/`break`
        // leaves them to the caller's or the loop's next release).
        if (drain && fellOff) line("grav_pool_drain(" + mark + ");");
    }
    // Normal exit: run this block's defers, most recent first.
    if (fellOff) {
        for (size_t i = cleanups_.size(); i-- > base + 1;) {
            if (cleanups_[i].kind == Cleanup::Code) { line(cleanups_[i].code); continue; }
            if (cleanups_[i].kind != Cleanup::Defer) continue;
            std::vector<Cleanup> saved = cleanups_;
            cleanups_.resize(i); // a deferred body sees only the cleanups outside it
            emitBraced(*saved[i].body);
            cleanups_ = std::move(saved);
        }
    }
    cleanups_.resize(base);
    curBlock_ = outerBlock;
    curStmt_ = outerStmt;
}

void CodeGen::emitUnwind(bool toLoop, const std::string &labelId) {
    for (size_t i = cleanups_.size(); i-- > 0;) {
        const Cleanup c = cleanups_[i];
        if (c.kind == Cleanup::Loop) {
            if (toLoop && (labelId.empty() || c.label == labelId)) return;
            continue;
        }
        if (c.kind == Cleanup::Scope) continue;
        if (c.kind == Cleanup::Code) { line(c.code); continue; }
        if (c.kind == Cleanup::Try) line("grav_jmp_top = " + c.tryVar + ";");
        if (c.body) {
            std::vector<Cleanup> saved = cleanups_;
            cleanups_.resize(i);
            emitBraced(*c.body);
            cleanups_ = std::move(saved);
        }
    }
}

// The C name of an enclosing loop's label (set up by emitLoopBody's caller).
std::string CodeGen::loopLabelId(const std::string &label) const {
    for (size_t i = loopLabels_.size(); i-- > 0;)
        if (loopLabels_[i].first == label) return loopLabels_[i].second;
    return "";
}

// A labeled loop's body ends with `<id>_next:`, where `continue <label>` jumps
// (after the iteration's cleanups); `break <label>` jumps to `<id>_done:` right
// after the loop.
void CodeGen::emitLoopBody(const Block &body, const std::string &label) {
    std::string id = label.empty() ? "" : loopLabelId(label);
    cleanups_.push_back({Cleanup::Loop, "", nullptr, "", id});
    std::string varRelease = loopVarRelease_;
    loopVarRelease_.clear();
    if (!varRelease.empty()) cleanups_.push_back({Cleanup::Code, "", nullptr, varRelease});
    indent_++;
    if (!loopMarks_.empty() && !loopMarks_.back().empty())
        line("grav_pool_drain(" + loopMarks_.back() + ");"); // the condition's temporaries
    emitBlock(body);
    if (!varRelease.empty()) {
        line(varRelease); // end of an iteration
        cleanups_.pop_back();
    }
    if (!id.empty()) line(id + "_next: ;");
    indent_--;
    cleanups_.pop_back();
}

// On the exception path: run `finally` with the pending exception set aside (an
// exception thrown and caught inside it must not replace it), then re-raise it.
void CodeGen::emitFinallyThenRethrow(const Block *fin) {
    if (fin) {
        std::string sv = "__pend" + std::to_string(tryCounter_++);
        line("{");
        indent_++;
        line("GravExc* " + sv + " = (GravExc*)grav_alloc(sizeof(GravExc));");
        line("grav_exc_save(" + sv + ");");
        emitBraced(*fin);
        line("grav_exc_restore(" + sv + ");");
        line("free(" + sv + ");");
        indent_--;
        line("}");
    }
    line("grav_rethrow();");
}

void CodeGen::emitTry(const TryStmt &s) {
    std::string t = "__try" + std::to_string(tryCounter_++);
    std::string exc = "grav_current_exc";
    const Block *fin = s.hasFinally ? &s.finallyBlock : nullptr;
    line("{");
    indent_++;
    line("int " + t + " = grav_try_push();");
    line("int " + t + "_nf = grav_nframes;"); // frame depth to restore on unwind
    line("size_t " + t + "_ap = grav_pool_top;"); // release-list height to drain back to
    line("if (setjmp(grav_jmp_stack[" + t + "]) == 0) {");
    indent_++;
    cleanups_.push_back({Cleanup::Try, t, fin});
    emitBlock(s.tryBlock);
    cleanups_.pop_back();
    line("grav_jmp_top = " + t + ";"); // normal completion: pop
    indent_--;
    line("} else {");
    indent_++;
    line("grav_jmp_top = " + t + ";"); // exception in flight: pop, then handle
    line("grav_frames_restore(" + t + "_nf);"); // unwinding skipped grav_leave()s
    line("grav_pool_drain(" + t + "_ap);"); // temporaries of the abandoned statements
    // Clauses are tested in order; the first matching class handles it. With a
    // `finally`, the handlers run in their own protected region so an exception
    // escaping a handler (e.g. a re-throw) still runs `finally` on its way out.
    bool guard = fin && !s.catches.empty();
    std::string tc = t + "_c";
    if (guard) {
        line("int " + tc + " = grav_try_push();");
        line("if (setjmp(grav_jmp_stack[" + tc + "]) == 0) {");
        indent_++;
    }
    bool first = true;
    for (const auto &c : s.catches) {
        std::string ct = structName(c.type.name);
        line(std::string(first ? "if" : "} else if") + " (grav_is_instance(" + exc + ".value, &" +
             mangle(c.type.name) + "_typeinfo)) {");
        first = false;
        indent_++;
        // The handler owns the caught object, released when the handler ends.
        line(ct + "* " + c.var + " = (" + ct + "*)grav_exc_take();");
        line("(void)" + c.var + ";");
        bool reg = blockMayThrow(c.block);
        if (reg) line("grav_uw_push((void*)&" + c.var + ", grav_uw_obj);");
        std::string varRelease = std::string(reg ? "grav_uw_top--; " : "") + "grav_release((void*)" + c.var + ");";
        cleanups_.push_back({Cleanup::Code, "", nullptr, varRelease});
        // A `return`/`break` out of the handler must still run `finally`.
        if (guard) cleanups_.push_back({Cleanup::Try, tc, fin});
        emitBlock(c.block);
        if (guard) cleanups_.pop_back();
        line(varRelease);
        cleanups_.pop_back();
        indent_--;
    }
    if (!s.catches.empty()) {
        line("} else {");
        indent_++;
    }
    if (guard) line("grav_jmp_top = " + tc + ";");
    emitFinallyThenRethrow(fin); // unhandled here: propagate (after finally)
    if (!s.catches.empty()) {
        indent_--;
        line("}");
    }
    if (guard) {
        line("grav_jmp_top = " + tc + ";"); // handler completed normally
        indent_--;
        line("} else {");
        indent_++;
        line("grav_jmp_top = " + tc + ";"); // a handler threw: finally, then propagate
        line("grav_frames_restore(" + t + "_nf);");
        emitFinallyThenRethrow(fin);
        indent_--;
        line("}");
    }
    indent_--;
    line("}");
    if (fin) emitBraced(*fin); // normal + handled paths
    indent_--;
    line("}");
}

// A labeled loop's C name for its `_next` / `_done` jump targets ("" if unlabeled).
std::string CodeGen::pushLoopLabel(const std::string &label) {
    if (label.empty()) return "";
    std::string id = "grav_loop" + std::to_string(switchCounter_++) + "_" + label;
    loopLabels_.push_back({label, id});
    return id;
}

void CodeGen::popLoopLabel(const std::string &id) {
    if (id.empty()) return;
    line(id + "_done: ;");
    loopLabels_.pop_back();
}

// A `for … in` whose body can autorelease releases what each iteration left at
// the start of the next one and after the loop (see the loops in codegen_stmt).
void CodeGen::forInMark(const ForInStmt &s) {
    if (!exitSkipsDrain(s.body, false, true)) { loopMarks_.push_back(""); return; }
    std::string m = "__lp" + std::to_string(poolCounter_++);
    line("size_t " + m + " = grav_pool_top;");
    loopMarks_.push_back(m);
}

void CodeGen::forInEnd() {
    if (!loopMarks_.back().empty()) line("grav_pool_drain(" + loopMarks_.back() + ");");
    loopMarks_.pop_back();
}

void CodeGen::emitForIn(const ForInStmt &s) {
    std::string labelId = pushLoopLabel(s.label);
    std::string n = std::to_string(switchCounter_++);
    std::string vty = cTy(s.varType);
    if (s.iterKind == ForInKind::Range) {
        // `for (i in lo..hi step s)` -> a counting C loop; bounds evaluated once.
        std::string hi = "__hi" + n;
        long long stepVal = 1;
        bool constStep = !s.step || constInt(s.step.get(), stepVal);
        std::string lt = s.inclusive ? " <= " : " < ";
        std::string gt = s.inclusive ? " >= " : " > ";
        forInMark(s);
        // The counter never steps past the bound, so a bound or step near the
        // type's limit cannot wrap it around into a loop without end. `lo..hi` by
        // +1 or -1 cannot overflow and keeps the plain C loop. The other forms
        // count iterations instead: the distance from lo to hi (exact in unsigned
        // arithmetic for any two values) over the step is the index of the last
        // one, and the counter moves in unsigned arithmetic, so it never
        // overflows. A body that stores into the counter keeps it in charge: the
        // next value is taken only while the distance left holds a whole step.
        std::string i = s.var, U = "(unsigned long long)";
        bool plain = constStep && !s.inclusive && (stepVal == 1 || stepVal == -1);
        bool closeBlock = false;
        if (plain) {
            std::string head = "for (" + vty + " " + i + " = " + emitExpr(*s.lo) + ", " + hi + " = " + emitExpr(*s.hi);
            line(head + "; " + i + (stepVal > 0 ? lt : gt) + hi + "; " + i + (stepVal > 0 ? "++" : "--") + ") {");
        } else {
            std::string st = constStep ? "(" + std::to_string(stepVal) + "LL)" : "__st" + n;
            std::string up = constStep ? (stepVal > 0 ? "1" : "0") : "(" + st + " > 0)";
            std::string dist = "(" + up + " ? " + U + hi + " - " + U + i + " : " + U + i + " - " + U + hi + ")";
            std::string mag = "(" + up + " ? " + U + st + " : 0ULL - " + U + st + ")";
            std::string go = "(" + up + " ? " + i + lt + hi + " : " + i + gt + hi + ")";
            line("{");
            indent_++;
            closeBlock = true;
            line(vty + " " + i + " = " + emitExpr(*s.lo) + ", " + hi + " = " + emitExpr(*s.hi) + ";");
            if (!constStep) {
                line("long long " + st + " = " + emitExpr(*s.step) + ";");
                line("if (" + st + " == 0) grav_fault_step();");
            }
            if (!s.varAssigned) {
                std::string last = "grav_last" + n, k = "grav_k" + n;
                line("if (" + go + ") {");
                indent_++;
                line("unsigned long long " + last + " = (" + dist + (s.inclusive ? "" : " - 1") + ") / " + mag + ";");
                line("for (unsigned long long " + k + " = 0; " + k + " <= " + last + "; " + k + "++, " + i + " = (" +
                     vty + ")(" + U + i + " + " + U + st + ")) {");
            } else {
                std::string g = "grav_go" + n;
                std::string ahead = "(" + up + " ? " + i + " < " + hi + " : " + i + " > " + hi + ")";
                std::string more = "(" + ahead + " && " + dist + (s.inclusive ? " >= " : " > ") + mag + ")";
                line("for (int " + g + " = " + go + "; " + g + "; " + g + " = " + more + ", " + i + " = " + g + " ? (" +
                     vty + ")(" + U + i + " + " + U + st + ") : " + i + ") {");
            }
        }
        emitLoopBody(s.body, s.label);
        line("}");
        if (closeBlock) {
            if (!s.varAssigned) { indent_--; line("}"); }
            indent_--;
            line("}");
        }
        popLoopLabel(labelId);
        forInEnd();
        return;
    }

    bool ownedSrc = false, srcReg = false, ownedIter = false;
    // Element loops: bind the iterable once, then index it.
    std::string idx = s.indexVar.empty() ? "__i" + n : s.indexVar;
    std::string src = "__it" + n;
    std::string elem, count;
    line("{");
    indent_++;
    auto srcTemps = hoistTemps(s.lo.get());
    switch (s.iterKind) {
        case ForInKind::Array: {
            // Iterate in place through a pointer when the array is addressable,
            // instead of copying the whole value struct.
            std::string at = cTy(s.lo->type);
            if (isSimpleLvalue(*s.lo)) {
                line(at + "* " + src + " = &(" + emitExpr(*s.lo) + ");");
                elem = src + "->data[" + idx + "]";
            } else {
                line(at + " " + src + " = " + emitExpr(*s.lo) + ";");
                elem = src + ".data[" + idx + "]";
            }
            count = std::to_string(s.lo->type.arrayLen);
            break;
        }
        case ForInKind::Slice: {
            std::string base = emitExpr(*s.lo);
            line(cTy(s.varType) + "* " + src + " = " + base + ";");
            line("int " + src + "_n = " + base + "__n;");
            elem = src + "[" + idx + "]";
            count = src + "_n";
            break;
        }
        case ForInKind::Bytes:
            line("GravBytes " + src + " = " + emitExpr(*s.lo) + ";");
            elem = src + ".data[" + idx + "]";
            count = "(int)" + src + ".len";
            break;
        case ForInKind::Chars:
            // The string is held for the loop; each character is a fresh string.
            line("const char* " + src + " = " + emitOwned(*s.lo, s.lo->type) + ";");
            srcReg = blockMayThrow(s.body);
            if (srcReg) line(unwindPush(s.lo->type, src));
            cleanups_.push_back({Cleanup::Code, "", nullptr, ownedRelease(s.lo->type, src, srcReg)});
            ownedSrc = true;
            break;
        case ForInKind::Object:
        case ForInKind::Iterator:
        default:
            // The collection is owned for the whole loop (an iteration's releases
            // must not free a collection the loop expression just made).
            line(cTy(s.lo->type) + " " + src + " = " + emitOwned(*s.lo, s.lo->type) + ";");
            if (refKind(s.lo->type) != RefKind::None) {
                line(unwindPush(s.lo->type, src));
                cleanups_.push_back({Cleanup::Code, "", nullptr, ownedRelease(s.lo->type, src, true)});
                ownedSrc = true;
            }
            if (s.iterKind == ForInKind::Iterator) {
                // The iterator iterator() gives is owned for the loop as well.
                std::string it = src;
                if (!s.iterMethod.empty()) {
                    it = src + "_it";
                    line(cTy(s.iterType) + " " + it + " = " + methodCall(src, s.lo->type, s.iterMethod, "") + ";");
                    if (refKind(s.iterType) != RefKind::None) {
                        line(unwindPush(s.iterType, it));
                        cleanups_.push_back({Cleanup::Code, "", nullptr, ownedRelease(s.iterType, it, true)});
                        ownedIter = true;
                    }
                }
                count = methodCall(it, s.iterType, s.hasNextMethod, "");
                elem = methodCall(it, s.iterType, s.nextMethod, "");
                break;
            }
            // length() is re-read each step so the loop tolerates appends.
            count = methodCall(src, s.lo->type, s.lenMethod, "");
            elem = methodCall(src, s.lo->type, s.getMethod, idx);
            break;
    }
    endTemps(srcTemps);
    forInMark(s);
    if (s.iterKind == ForInKind::Chars) {
        std::string pos = src + "_p", len = src + "_l";
        line("for (int " + idx + " = 0, " + pos + " = 0, " + len + " = 0; " + src + "[" + pos + "]; " + idx +
             "++, " + pos + " += " + len + ") {");
        indent_++;
        line(len + " = grav_utf8_len(" + src + " + " + pos + ");");
        elem = "grav_str_slice(" + src + " + " + pos + ", " + len + ")";
    } else if (s.iterKind == ForInKind::Iterator) {
        line("for (int " + idx + " = 0; " + count + "; " + idx + "++) {");
        indent_++;
    } else {
        line("for (int " + idx + " = 0; " + idx + " < " + count + "; " + idx + "++) {");
        indent_++;
    }
    // An element from get(i) is the loop variable's own reference: released at
    // the end of the iteration (and by break/continue/return on the way out).
    bool ownedVar = (s.iterKind == ForInKind::Object || s.iterKind == ForInKind::Iterator ||
                     s.iterKind == ForInKind::Chars) &&
                    refKind(s.varType) != RefKind::None;
    line(vty + " " + s.var + " = " + elem + ";");
    bool varReg = ownedVar && blockMayThrow(s.body);
    if (varReg) line(unwindPush(s.varType, s.var));
    indent_--;
    if (ownedVar) loopVarRelease_ = ownedRelease(s.varType, s.var, varReg);
    // A one-byte character is a permanent string (grav_str_slice): nothing to release.
    if (ownedVar && s.iterKind == ForInKind::Chars)
        loopVarRelease_ = std::string(varReg ? "grav_uw_top--; " : "") + "if (" + src + "_l > 1) " +
                          releaseOf(s.varType, s.var);
    emitLoopBody(s.body, s.label);
    line("}");
    popLoopLabel(labelId); // `break <label>` still releases the iterated collection
    forInEnd();
    if (ownedIter) {
        line(cleanups_.back().code);
        cleanups_.pop_back();
    }
    if (ownedSrc) {
        line(cleanups_.back().code);
        cleanups_.pop_back();
    }
    indent_--;
    line("}");
}

// ---------------------------------------------------------------------------
// setjmp safety: locals written inside `try` must be volatile, or an optimizing
// C compiler may keep them in registers that longjmp restores to stale values.
// ---------------------------------------------------------------------------

void CodeGen::collectTryAssigned(const Block &b, int tryDepth) {
    for (const auto &s : b.statements) collectTryAssignedStmt(*s, tryDepth);
}

void CodeGen::collectTryAssignedStmt(const Stmt &s, int depth) {
    auto noteExpr = [&](const Expr *e) {
        if (!e || depth == 0) return;
        if (auto *id = as<const IncDecExpr>(e))
            if (auto *n = as<const NameExpr>(id->target.get()))
                volatileNames_.insert(n->name);
    };
    if (auto *x = as<const AssignStmt>(&s)) {
        if (depth > 0)
            if (auto *n = as<const NameExpr>(x->target.get()))
                volatileNames_.insert(n->name);
    } else if (auto *x = as<const ExprStmt>(&s)) {
        noteExpr(x->expr.get());
    } else if (auto *x = as<const BlockStmt>(&s)) {
        collectTryAssigned(x->block, depth);
    } else if (auto *x = as<const IfStmt>(&s)) {
        collectTryAssigned(x->thenBlock, depth);
        if (x->elseStmt) collectTryAssignedStmt(*x->elseStmt, depth);
    } else if (auto *x = as<const WhileStmt>(&s)) {
        collectTryAssigned(x->body, depth);
    } else if (auto *x = as<const DoWhileStmt>(&s)) {
        collectTryAssigned(x->body, depth);
    } else if (auto *x = as<const ForStmt>(&s)) {
        if (x->init) collectTryAssignedStmt(*x->init, depth);
        if (x->update) collectTryAssignedStmt(*x->update, depth);
        collectTryAssigned(x->body, depth);
    } else if (auto *x = as<const ForInStmt>(&s)) {
        collectTryAssigned(x->body, depth);
    } else if (auto *x = as<const SwitchStmt>(&s)) {
        for (const auto &c : x->cases) collectTryAssigned(c.body, depth);
        if (x->hasDefault) collectTryAssigned(x->defaultBody, depth);
    } else if (auto *x = as<const DeferStmt>(&s)) {
        collectTryAssigned(x->body, depth);
    } else if (auto *x = as<const TryStmt>(&s)) {
        collectTryAssigned(x->tryBlock, depth + 1);
        // Handlers run inside a setjmp region of their own when there is a finally.
        for (const auto &c : x->catches) collectTryAssigned(c.block, depth + (x->hasFinally ? 1 : 0));
        collectTryAssigned(x->finallyBlock, depth);
    }
}

void CodeGen::beginBody(const Block &body) {
    volatileNames_.clear();
    cleanups_.clear();
    curSrcLine_ = 0;
    collectTryAssigned(body, 0);
    // A return inside a statement that would drain the release list when it
    // falls through skips that drain, so such a function records the list's
    // height and drains back to it wherever it returns. Results are +1, so
    // nothing they need goes.
    curMethodBorrowsSelf_ = false;
    fnPoolMark_.clear();
    if (exitSkipsDrain(body, false, false)) {
        fnPoolMark_ = "__fn_ap" + std::to_string(poolCounter_++);
        line("size_t " + fnPoolMark_ + " = grav_pool_top;");
    }
    planStackPromotion(body);
}

// ---------------------------------------------------------------------------
// Line marks: only statements that can call out (and so appear as a caller
// frame in a trace, or throw) need `GRAV_LINE`; pure arithmetic skips it.
// ---------------------------------------------------------------------------

bool CodeGen::exprMayCall(const Expr *e) const {
    if (!e) return false;
    if (e->mayCallKnown >= 0) return e->mayCallKnown;
    bool r = exprMayCallUncached(e);
    e->mayCallKnown = r;
    return r;
}
bool CodeGen::exprMayCallUncached(const Expr *e) const {
    if (auto *c = as<const CallExpr>(e); c && c->kind == CallKind::Builtin && c->targetName.rfind("__rest", 0) == 0)
        return false; // a variadic parameter's size() / isEmpty()
    if (as<const CallExpr>(e) || as<const NewExpr>(e) ||
        as<const CBlockExpr>(e))
        return true;
    if (as<const IntLiteralExpr>(e) || as<const FloatLiteralExpr>(e) ||
        as<const BoolLiteralExpr>(e) || as<const StringLiteralExpr>(e) ||
        as<const NullLiteralExpr>(e) || as<const NameExpr>(e) ||
        as<const SelfExpr>(e) || as<const SizeofExpr>(e) ||
        as<const LambdaExpr>(e))
        return false;
    if (auto *x = as<const BinaryExpr>(e))
        return !x->overloadMethod.empty() || exprMayCall(x->left.get()) ||
               exprMayCall(x->right.get());
    if (auto *x = as<const UnaryExpr>(e)) return exprMayCall(x->operand.get());
    if (auto *x = as<const TernaryExpr>(e))
        return exprMayCall(x->cond.get()) || exprMayCall(x->thenExpr.get()) ||
               exprMayCall(x->elseExpr.get());
    if (auto *x = as<const AsExpr>(e)) return exprMayCall(x->operand.get());
    if (auto *x = as<const CastExpr>(e)) return exprMayCall(x->operand.get());
    if (auto *x = as<const IsExpr>(e)) return exprMayCall(x->operand.get());
    if (auto *x = as<const AddrOfExpr>(e)) return exprMayCall(x->operand.get());
    if (auto *x = as<const DerefExpr>(e)) return exprMayCall(x->operand.get());
    if (auto *x = as<const IncDecExpr>(e)) return exprMayCall(x->target.get());
    if (auto *x = as<const IndexExpr>(e))
        return !x->overloadClass.empty() || exprMayCall(x->base.get()) ||
               exprMayCall(x->index.get());
    if (auto *x = as<const MemberExpr>(e)) return exprMayCall(x->object.get());
    if (auto *x = as<const ArrayLiteralExpr>(e)) {
        for (const auto &el : x->elements) if (exprMayCall(el.get())) return true;
        return false;
    }
    if (auto *x = as<const StructLiteralExpr>(e)) {
        for (const auto &f : x->fields) if (exprMayCall(f.value.get())) return true;
        return false;
    }
    return true; // unknown node: be conservative
}

bool CodeGen::stmtMayCall(const Stmt &s) const {
    if (auto *x = as<const LetStmt>(&s)) return exprMayCall(x->init.get());
    if (auto *x = as<const AssignStmt>(&s))
        return exprMayCall(x->target.get()) || exprMayCall(x->value.get());
    if (auto *x = as<const ReturnStmt>(&s)) return exprMayCall(x->value.get());
    if (auto *x = as<const ExprStmt>(&s)) return exprMayCall(x->expr.get());
    if (auto *x = as<const IfStmt>(&s)) return exprMayCall(x->cond.get());
    if (auto *x = as<const WhileStmt>(&s)) return exprMayCall(x->cond.get());
    if (auto *x = as<const DoWhileStmt>(&s)) return exprMayCall(x->cond.get());
    if (auto *x = as<const ForStmt>(&s))
        return (x->init && stmtMayCall(*x->init)) || exprMayCall(x->cond.get()) ||
               (x->update && stmtMayCall(*x->update));
    if (auto *x = as<const ForInStmt>(&s))
        return x->iterKind == ForInKind::Object || x->iterKind == ForInKind::Iterator || exprMayCall(x->lo.get()) ||
               exprMayCall(x->hi.get()) || exprMayCall(x->step.get());
    if (auto *x = as<const SwitchStmt>(&s)) return exprMayCall(x->subject.get());
    if (as<const ThrowStmt>(&s)) return true;
    return false; // blocks, try, break/continue: their inner statements mark themselves
}

// Whether evaluating `e` can raise: a call (which may throw) or a run-time
// fault (an index out of range, a division by zero, a null access, a failed
// `as`), which throws IndexError/ArithmeticError or panics.
bool CodeGen::exprMayThrow(const Expr *e) const {
    if (!e) return false;
    if (e->mayThrowKnown >= 0) return e->mayThrowKnown;
    bool r = exprMayThrowUncached(e);
    e->mayThrowKnown = r;
    return r;
}
bool CodeGen::exprMayThrowUncached(const Expr *e) const {
    if (exprMayCall(e)) return true; // also true for any node it does not know
    // What is left is literals, names and built-in operators.
    if (as<const IndexExpr>(e) || as<const DerefExpr>(e) ||
        as<const AsExpr>(e) || as<const CastExpr>(e))
        return true;
    if (auto *x = as<const BinaryExpr>(e))
        return x->op == BinaryOp::Div || x->op == BinaryOp::Mod || exprMayThrow(x->left.get()) ||
               exprMayThrow(x->right.get());
    if (auto *x = as<const UnaryExpr>(e)) return exprMayThrow(x->operand.get());
    if (auto *x = as<const TernaryExpr>(e))
        return exprMayThrow(x->cond.get()) || exprMayThrow(x->thenExpr.get()) ||
               exprMayThrow(x->elseExpr.get());
    if (auto *x = as<const IsExpr>(e)) return exprMayThrow(x->operand.get());
    if (auto *x = as<const AddrOfExpr>(e)) return exprMayThrow(x->operand.get());
    if (auto *x = as<const IncDecExpr>(e)) return exprMayThrow(x->target.get());
    if (auto *x = as<const MemberExpr>(e)) {
        // Through a reference that may be null (`?.` checks first; a string or a
        // value struct is never null).
        const TypeRef &ot = x->object->type;
        RefKind k = refKind(ot);
        if (!x->optional && (ot.isPointer() || k == RefKind::Obj || k == RefKind::Iface || k == RefKind::Any))
            return true;
        return exprMayThrow(x->object.get());
    }
    if (auto *x = as<const ArrayLiteralExpr>(e)) {
        for (const auto &el : x->elements) if (exprMayThrow(el.get())) return true;
        return false;
    }
    if (auto *x = as<const StructLiteralExpr>(e)) {
        for (const auto &f : x->fields) if (exprMayThrow(f.value.get())) return true;
        return false;
    }
    return false;
}

// Whether running `s`, including its nested blocks, can raise an exception or a
// panic that unwinds this frame.
bool CodeGen::stmtMayThrow(const Stmt &s) const {
    if (auto *x = as<const LetStmt>(&s)) return exprMayThrow(x->init.get());
    if (auto *x = as<const AssignStmt>(&s))
        return exprMayThrow(x->target.get()) || exprMayThrow(x->value.get());
    if (auto *x = as<const ReturnStmt>(&s)) return exprMayThrow(x->value.get());
    if (auto *x = as<const ExprStmt>(&s)) return exprMayThrow(x->expr.get());
    if (auto *x = as<const BlockStmt>(&s)) return blockMayThrow(x->block);
    if (auto *x = as<const IfStmt>(&s))
        return exprMayThrow(x->cond.get()) || blockMayThrow(x->thenBlock) ||
               (x->elseStmt && stmtMayThrow(*x->elseStmt));
    if (auto *x = as<const WhileStmt>(&s)) return exprMayThrow(x->cond.get()) || blockMayThrow(x->body);
    if (auto *x = as<const DoWhileStmt>(&s)) return exprMayThrow(x->cond.get()) || blockMayThrow(x->body);
    if (auto *x = as<const ForStmt>(&s))
        return (x->init && stmtMayThrow(*x->init)) || exprMayThrow(x->cond.get()) ||
               (x->update && stmtMayThrow(*x->update)) || blockMayThrow(x->body);
    if (auto *x = as<const ForInStmt>(&s))
        return x->iterKind == ForInKind::Object || x->iterKind == ForInKind::Iterator || exprMayThrow(x->lo.get()) || exprMayThrow(x->hi.get()) ||
               exprMayThrow(x->step.get()) || blockMayThrow(x->body);
    if (auto *x = as<const DeferStmt>(&s)) return blockMayThrow(x->body);
    if (auto *x = as<const SwitchStmt>(&s)) {
        if (exprMayThrow(x->subject.get())) return true;
        for (const auto &c : x->cases) {
            if (exprMayThrow(c.guard.get()) || blockMayThrow(c.body)) return true;
            for (const auto &v : c.values) if (exprMayThrow(v.get())) return true;
            for (const auto &v : c.rangeHi) if (exprMayThrow(v.get())) return true;
        }
        return blockMayThrow(x->defaultBody);
    }
    if (auto *x = as<const TryStmt>(&s)) {
        if (blockMayThrow(x->tryBlock) || blockMayThrow(x->finallyBlock)) return true;
        for (const auto &c : x->catches) if (blockMayThrow(c.block)) return true;
        return false;
    }
    if (as<const BreakStmt>(&s) || as<const ContinueStmt>(&s)) return false;
    return true; // throw, and anything unknown
}

bool CodeGen::blockMayThrow(const Block &b, size_t from) const {
    for (size_t i = from; i < b.statements.size(); i++)
        if (stmtMayThrow(*b.statements[i])) return true;
    return false;
}

} // namespace grav
