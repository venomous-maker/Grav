// Automatic reference counting.
//
// Reference types: class instances (and data enums), interface values, closures
// (their environments are counted objects), strings built at run time (counted
// blocks from the runtime's string allocator; literals and C strings are permanent
// and ignored by retain/release) and `any` values holding one of those.
//
// The rules the generated code follows:
//   - Owning places hold one reference each: local variables, object fields,
//     globals and static fields, closure environments, container slots (the
//     library retains/releases those explicitly with __retain/__release).
//   - A call or `new` hands its result to the caller (+1). Used inside an
//     expression it is put on the per-thread release list and released when the
//     statement ends, so a result is valid for exactly the statement that made it.
//   - Parameters and `self` are borrowed: the caller keeps the argument alive.
//   - Storing into an owning place retains the new value (or takes over a fresh
//     result) before releasing the old one.
//   - Places the compiler cannot follow (struct copies, fixed arrays, exceptions,
//     async task arguments) take a reference they never give back: a leak, never
//     a dangling pointer.
#include "codegen/codegen.h"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <unordered_map>
#include <vector>

#include "codegen/mangle.h"

namespace grav {

CodeGen::RefKind CodeGen::refKind(const TypeRef &t) const {
    if (t.isNamed()) {
        if (reg_->isInterface(t.name)) return RefKind::Iface;
        if (reg_->isClass(t.name)) return RefKind::Obj;
        if (reg_->isStruct(t.name) && valueHasRefs(t)) return RefKind::Value;
        return RefKind::None;
    }
    if (t.isArray()) return valueHasRefs(t) ? RefKind::Value : RefKind::None;
    if (t.kind == TypeRef::Kind::String) return RefKind::Str;
    if (t.isNullable() && t.elem->kind == TypeRef::Kind::String) return RefKind::Str; // may be NULL
    if (t.isFunction()) return RefKind::Fn;
    if (t.isAny()) return RefKind::Any;
    if (t.isFuture()) return RefKind::Task;   // a counted task record
    return RefKind::None;
}

bool CodeGen::valueHasRefs(const TypeRef &t) const {
    std::string key = valueTypeName(t);
    if (key.empty()) return false;
    auto it = valueRefsMemo_.find(key);
    if (it != valueRefsMemo_.end()) return it->second == 1;
    valueRefsMemo_[key] = 0; // value containment is acyclic; this only guards the walk
    bool has = false;
    if (t.isArray()) {
        has = t.elem && refKind(*t.elem) != RefKind::None;
    } else if (const StructInfo *si = reg_->strct(t.name)) {
        for (const auto &f : si->fields)
            if (refKind(f.type) != RefKind::None) { has = true; break; }
    }
    valueRefsMemo_[key] = has ? 1 : 0;
    return has;
}

std::string CodeGen::valueTypeName(const TypeRef &t) const {
    if (t.isArray()) return arrayStructName(t);
    if (t.isNamed() && reg_->isStruct(t.name)) return structName(t.name);
    return "";
}

// The ARC helpers of a value struct or fixed array `key` that holds references.
std::string CodeGen::emitValueArc(const std::string &key, const TypeRef &t) const {
    std::string ret, rel;
    auto member = [&](const TypeRef &ft, const std::string &m) {
        if (refKind(ft) == RefKind::None) return;
        ret += "    " + m + " = " + retainOf(ft, m) + ";\n";
        rel += "    " + releaseOf(ft, m) + "\n";
    };
    std::string pre;
    if (t.isArray()) {
        pre = "    for (int i = 0; i < " + std::to_string(t.arrayLen) + "; i++) {\n";
        member(*t.elem, "v.data[i]");
        ret = pre + ret + "    }\n";
        rel = pre + rel + "    }\n";
    } else if (const StructInfo *si = reg_->strct(t.name)) {
        for (const auto &f : si->fields) member(f.type, "v." + memberCName(f.name));
    }
    std::string out;
    out += "static GRAV_UNUSED " + key + " " + key + "__retain(" + key + " v) {\n" + ret + "    return v;\n}\n";
    out += "static GRAV_UNUSED void " + key + "__release(" + key + " v) {\n" + rel + "}\n";
    out += "static GRAV_UNUSED void " + key + "__release_box(void* p) { " + key + "__release(*(" + key + "*)p); }\n";
    std::string vis;
    if (t.isArray()) {
        std::string v = visitOf(*t.elem, "v.data[i]");
        if (!v.empty()) vis = "    for (int i = 0; i < " + std::to_string(t.arrayLen) + "; i++) { " + v + " }\n";
    } else if (const StructInfo *si = reg_->strct(t.name)) {
        for (const auto &f : si->fields) {
            std::string v = visitOf(f.type, "v." + memberCName(f.name));
            if (!v.empty()) vis += "    " + v + "\n";
        }
    }
    out += "static GRAV_UNUSED void " + key + "__visit(" + key + " v) {\n    (void)v;\n" + vis + "}\n";
    out += "static GRAV_UNUSED " + key + " " + key + "__autorelease(" + key + " v) { grav_autorelease_box(" + key +
           "__release_box, &v, sizeof v); return v; }\n\n";
    return out;
}

bool CodeGen::gcRelevant(const TypeRef &t) const {
    switch (refKind(t)) {
        case RefKind::Obj: case RefKind::Iface: case RefKind::Fn: case RefKind::Any: return true;
        case RefKind::Value:
            if (t.isArray()) return t.elem && gcRelevant(*t.elem);
            if (const StructInfo *si = reg_->strct(t.name))
                for (const auto &f : si->fields)
                    if (gcRelevant(f.type)) return true;
            return false;
        default: return false;
    }
}

std::string CodeGen::visitOf(const TypeRef &t, const std::string &c) const {
    if (!gcRelevant(t)) return "";
    switch (refKind(t)) {
        case RefKind::Obj: return "grav_gc_visit((void*)(" + c + "));";
        case RefKind::Iface: return "grav_gc_visit((" + c + ").obj);";
        case RefKind::Fn: return "grav_gc_visit((" + c + ").env);";
        case RefKind::Any: return "grav_gc_visit_any(" + c + ");";
        case RefKind::Value: return valueTypeName(t) + "__visit(" + c + ");";
        default: return "";
    }
}

namespace {
// Whether a `__visitRefs` body reports anything the collector cares about (an
// Array<int> instance's loop of __visit calls on ints does not).
using RelevantFn = std::function<bool(const TypeRef &)>;
bool visitsRelevant(const RelevantFn &g, const Block &b);
bool visitsRelevantStmt(const RelevantFn &g, const Stmt *s) {
    if (!s) return false;
    if (auto *x = as<const ExprStmt>(s)) {
        auto *c = as<const CallExpr>(x->expr.get());
        return c && c->kind == CallKind::Builtin && c->targetName == "__visit" && c->args.size() == 1 &&
               g(c->args[0]->type);
    }
    if (auto *x = as<const BlockStmt>(s)) return visitsRelevant(g, x->block);
    if (auto *x = as<const IfStmt>(s)) return visitsRelevant(g, x->thenBlock) || visitsRelevantStmt(g, x->elseStmt.get());
    if (auto *x = as<const WhileStmt>(s)) return visitsRelevant(g, x->body);
    if (auto *x = as<const ForStmt>(s)) return visitsRelevant(g, x->body);
    if (auto *x = as<const ForInStmt>(s)) return visitsRelevant(g, x->body);
    return false;
}
bool visitsRelevant(const RelevantFn &g, const Block &b) {
    for (const auto &s : b.statements)
        if (visitsRelevantStmt(g, s.get())) return true;
    return false;
}
} // namespace

std::string CodeGen::emitVisitFields(const std::string &classFq) {
    std::string body;
    for (const auto &f : collectFields(classFq)) {
        if (f.isWeak) continue; // weak references are not part of a cycle
        std::string v = visitOf(f.type, "self->" + memberCName(f.name));
        if (!v.empty()) body += "    " + v + "\n";
    }
    // Containers report the references in their buffers with a __visitRefs method.
    std::string impl = reg_->findMethodImpl(classFq, "__visitRefs");
    if (!impl.empty())
        if (const ClassInfo *ci = reg_->cls(impl); ci && ci->decl)
            for (const auto &m : ci->decl->methods)
                if (m.name == "__visitRefs" && m.hasBody && !m.stub && visitsRelevant([this](const TypeRef &t) { return gcRelevant(t); }, m.body))
                    body += "    " + methodCName(impl, "__visitRefs") + "((" + structName(impl) + "*)self);\n";
    if (body.empty()) return "0";
    std::string S = structName(classFq);
    std::string fn = mangle(classFq) + "__gc_visit";
    vtables_ += "static void " + fn + "(void* o) {\n    " + S + "* self = (" + S + "*)o;\n" + body + "}\n";
    return fn;
}

// The memory an object owns, for Mem.sizeOf: its allocation, the strings its
// fields hold, and what its class reports besides (__bytesExtra: a container's
// buffers).
std::string CodeGen::emitMemBytes(const std::string &classFq) {
    std::string body;
    for (const auto &f : collectFields(classFq)) {
        RefKind k = refKind(f.type);
        if (k == RefKind::Str) body += "    n += grav_mem_str(self->" + memberCName(f.name) + ");\n";
        else if (k == RefKind::Any) body += "    n += grav_mem_any(self->" + memberCName(f.name) + ");\n";
    }
    std::string impl = reg_->findMethodImpl(classFq, "__bytesExtra");
    if (!impl.empty()) body += "    n += " + methodCName(impl, "__bytesExtra") + "((" + structName(impl) + "*)self);\n";
    std::string S = structName(classFq);
    std::string fn = mangle(classFq) + "__mem_bytes";
    vtables_ += "static long long " + fn + "(void* o) {\n    " + S + "* self = (" + S + "*)o; (void)self;\n" +
                "    long long n = grav_mem_objblock(o, sizeof(" + S + "));\n" + body + "    return n;\n}\n";
    return fn;
}

std::string CodeGen::retainOf(const TypeRef &t, const std::string &c) const {
    switch (refKind(t)) {
        case RefKind::Obj: return "((" + cTy(t) + ")grav_retain((void*)(" + c + ")))";
        case RefKind::Iface: return "grav_iface_retain(" + c + ")";
        case RefKind::Fn: return "grav_fn_retain(" + c + ")";
        case RefKind::Any: return "grav_any_retain(" + c + ")";
        case RefKind::Str: return "grav_str_retain(" + c + ")";
        case RefKind::Task: return "grav_task_retain(" + c + ")";
        case RefKind::Value: return valueTypeName(t) + "__retain(" + c + ")";
        default: return c;
    }
}

std::string CodeGen::releaseOf(const TypeRef &t, const std::string &c) const {
    switch (refKind(t)) {
        case RefKind::Obj: return "grav_release((void*)(" + c + "));";
        case RefKind::Iface: return "grav_iface_release(" + c + ");";
        case RefKind::Fn: return "grav_fn_release(" + c + ");";
        case RefKind::Any: return "grav_any_release(" + c + ");";
        case RefKind::Str: return "grav_str_release(" + c + ");";
        case RefKind::Task: return "grav_task_release(" + c + ");";
        case RefKind::Value: return valueTypeName(t) + "__release(" + c + ");";
        default: return "";
    }
}

std::string CodeGen::unwindPush(const TypeRef &t, const std::string &var) const {
    std::string rel;
    switch (refKind(t)) {
        case RefKind::Obj: rel = "grav_uw_obj"; break;
        case RefKind::Iface: rel = "grav_uw_iface"; break;
        case RefKind::Fn: rel = "grav_uw_fn"; break;
        case RefKind::Any: rel = "grav_uw_any"; break;
        case RefKind::Str: rel = "grav_uw_str"; break;
        case RefKind::Task: rel = "grav_uw_task"; break;
        case RefKind::Value: rel = valueTypeName(t) + "__release_box"; break;
        default: return "";
    }
    return "grav_uw_push((void*)&" + var + ", " + rel + ");";
}

std::string CodeGen::ownedRelease(const TypeRef &t, const std::string &var, bool registered) const {
    std::string rel = releaseOf(t, var);
    return rel.empty() || !registered ? rel : "grav_uw_top--; " + rel;
}

// Whether a throw or fault can happen after `s` while its scope lasts: the statements
// after it in its block (a statement nested elsewhere, like a `for` header's
// `let`, is assumed to).
bool CodeGen::restOfBlockMayThrow(const Stmt &s) const {
    if (!curBlock_ || curStmt_ >= curBlock_->statements.size() ||
        curBlock_->statements[curStmt_].get() != &s)
        return true;
    return blockMayThrow(*curBlock_, curStmt_ + 1);
}

std::string CodeGen::autoreleaseOf(const TypeRef &t, const std::string &c) const {
    switch (refKind(t)) {
        case RefKind::Obj: return "((" + cTy(t) + ")grav_autorelease((void*)(" + c + ")))";
        case RefKind::Iface: return "grav_iface_autorelease(" + c + ")";
        case RefKind::Fn: return "grav_fn_autorelease(" + c + ")";
        case RefKind::Any: return "grav_any_autorelease(" + c + ")";
        case RefKind::Str: return "grav_str_autorelease(" + c + ")";
        case RefKind::Task: return "grav_task_autorelease(" + c + ")";
        case RefKind::Value: return valueTypeName(t) + "__autorelease(" + c + ")";
        default: return c;
    }
}

namespace {
// Whether every return in a body is `return self` (counting them in `returns`).
bool onlyReturnsSelf(const Block &b, int &returns);
bool onlyReturnsSelfStmt(const Stmt *s, int &returns) {
    if (auto *r = as<const ReturnStmt>(s)) {
        if (!r->value || !as<const SelfExpr>(r->value.get())) return false;
        returns++;
        return true;
    }
    if (auto *x = as<const BlockStmt>(s)) return onlyReturnsSelf(x->block, returns);
    if (auto *x = as<const IfStmt>(s))
        return onlyReturnsSelf(x->thenBlock, returns) && (!x->elseStmt || onlyReturnsSelfStmt(x->elseStmt.get(), returns));
    if (auto *x = as<const WhileStmt>(s)) return onlyReturnsSelf(x->body, returns);
    if (auto *x = as<const DoWhileStmt>(s)) return onlyReturnsSelf(x->body, returns);
    if (auto *x = as<const ForStmt>(s)) return onlyReturnsSelf(x->body, returns);
    if (auto *x = as<const ForInStmt>(s)) return onlyReturnsSelf(x->body, returns);
    if (auto *x = as<const SwitchStmt>(s)) {
        for (const auto &c : x->cases) if (!onlyReturnsSelf(c.body, returns)) return false;
        return onlyReturnsSelf(x->defaultBody, returns);
    }
    // Keep the convention simple around unwinding.
    if (as<const TryStmt>(s) || as<const DeferStmt>(s)) return false;
    return true;
}
bool onlyReturnsSelf(const Block &b, int &returns) {
    for (const auto &st : b.statements)
        if (!onlyReturnsSelfStmt(st.get(), returns)) return false;
    return true;
}
} // namespace

// A method that only ever returns `self`, is the one implementation of its name
// in its class hierarchy and is no interface's method, returns its receiver
// borrowed: no retain in the method and nothing for the caller to release, so
// fluent chains (`sb.append(a).append(b)`, `json.set(..).set(..)`) do no counting.
// The receiver is alive for the whole expression anyway, held by whoever made it.
bool CodeGen::returnsSelfBorrowed(const std::string &classFq, const std::string &method) const {
    const MethodInfo *mi = reg_->findMethod(classFq, method);
    if (!mi || mi->isStatic || !mi->decl || !mi->hasBody || mi->stub) return false;
    std::string key = mi->definingClass + ":" + method;
    if (auto it = selfReturnCache_.find(key); it != selfReturnCache_.end()) return it->second;
    bool ok = refKind(mi->returnType) == RefKind::Obj && !reg_->isOverridden(mi->definingClass, method) &&
              !reg_->interfaceDeclares(mi->sourceName.empty() ? method : mi->sourceName);
    if (ok) {
        if (const ClassInfo *ci = reg_->cls(mi->definingClass)) {
            std::vector<std::string> bases = ci->extraBases;
            if (!ci->baseClass.empty()) bases.push_back(ci->baseClass);
            for (const auto &b : bases)
                if (reg_->findMethod(b, method)) ok = false;   // it overrides a base method
        }
    }
    if (ok) {
        int returns = 0;
        ok = onlyReturnsSelf(mi->decl->body, returns) && returns > 0;
    }
    selfReturnCache_[key] = ok;
    return ok;
}

namespace {
// Whether inline C can release nothing: it calls only atomics, locks and memory
// or string helpers (anything else might call into the runtime and release).
bool cBlockReleaseFree(const std::string &code) {
    static const std::set<std::string> ok = {
        "if", "while", "for", "return", "switch", "sizeof", "pthread_mutex_lock", "pthread_mutex_unlock",
        "pthread_mutex_trylock", "pthread_rwlock_rdlock", "pthread_rwlock_wrlock", "pthread_rwlock_unlock",
        "pthread_cond_signal", "pthread_cond_broadcast", "memcpy", "memmove", "memcmp", "memchr", "memset",
        "strlen", "strcmp", "strncmp", "strchr", "grav_str_len", "grav_streq"};
    for (const char *bad : {"release", "free", "drain", "unwind", "longjmp", "panic", "throw"})
        if (code.find(bad) != std::string::npos) return false;
    for (size_t i = 0; i < code.size(); ++i) {
        if (!(std::isalpha((unsigned char)code[i]) || code[i] == '_')) continue;
        if (i > 0 && (std::isalnum((unsigned char)code[i - 1]) || code[i - 1] == '_')) continue;
        size_t j = i;
        while (j < code.size() && (std::isalnum((unsigned char)code[j]) || code[j] == '_')) ++j;
        size_t k = j;
        while (k < code.size() && std::isspace((unsigned char)code[k])) ++k;
        if (k < code.size() && code[k] == '(') {
            std::string id = code.substr(i, j - i);
            if (!ok.count(id) && id.rfind("__atomic_", 0) != 0 && id.rfind("__builtin_", 0) != 0) return false;
        }
        i = j - 1;
    }
    return true;
}
} // namespace

// Release-free code: code that can drop no reference while it runs. It stores
// no reference outside its own locals (a constructor may also set the fields of
// the object it is building, which nothing else can see yet), creates only
// objects that are themselves built release-free and have no destructor in
// their chain, creates no closure, may throw (but catches nothing and defers
// nothing), calls only release-free methods (directly: not through a function
// value, an interface or an overridden method; on `self` the exact class is
// used when it is known) and runs only inline C that cannot release. Everything
// it can reach then stays held by whatever held it before the call, so a
// receiver or argument read from a field needs no extra reference for the call
// (`self.items.size()`, `self.cells[i]`).
//
// Why each rule:
//  - a string stored into a field, element or global releases the string that
//    was there, which a caller may have passed in borrowed (`s.rename(s.name)`);
//    a string local holds its own reference, so storing into one is fine;
//  - a new object is unreachable from the caller's state, so setting its fields
//    (its constructor) cannot drop anything the caller can see, and with no
//    destructor anywhere in its chain dropping it runs no code;
//  - a throw that leaves the outermost release-free call abandons the caller's
//    statement, so its borrowed values are never used again; but grav_throw
//    first releases the previously caught exception (a destructor may run) and
//    the unwind then runs `defer`/`finally` code, so a body that could keep
//    going after a throw (`try`, `defer`) is not release-free;
//  - a throw also calls describe() on the thrown object, a virtual call that is
//    checked against the exact class when the thrown value is `new X(...)`;
//  - hidden calls (operator methods, `for` loops over objects or iterators, a
//    getter behind a property, str() of an object) are checked like calls.
//
// Recursion is assumed release-free while being worked out; a result that rests
// on such an assumption is kept only once the outermost question succeeds (a
// failure higher up may have been the assumption itself).
bool CodeGen::releaseFree(const MethodInfo *mi) const { return releaseFreeMethod(mi, ""); }

bool CodeGen::releaseFreeMethod(const MethodInfo *mi, const std::string &exactSelf) const {
    if (!mi || !mi->decl || !mi->hasBody || mi->stub || mi->isAbstract) return false;
    return releaseFreeBody(mi, mi->decl->body, false, exactSelf);
}

bool CodeGen::releaseFreeBody(const void *key, const Block &body, bool ctorSelf,
                              const std::string &exactSelf) const {
    RFKey k{key, exactSelf, ctorSelf};
    if (auto it = releaseFreeCache_.find(k); it != releaseFreeCache_.end()) return it->second != 2;  // (3: assumed)
    releaseFreeCache_[k] = 3;
    ++releaseFreeDepth_;
    bool ok = true;
    auto onStmt = [&](Stmt &s) {
        if (ok && !releaseFreeStmt(s, ctorSelf)) ok = false;
    };
    auto onExpr = [&](Expr &e) {
        if (ok && !releaseFreeNode(e, ctorSelf, exactSelf)) ok = false;
    };
    for (auto &st : body.statements) {
        visitStmt(*st, onStmt, onExpr);
        if (!ok) break;
    }
    --releaseFreeDepth_;
    if (!ok) {
        releaseFreeCache_[k] = 2;                       // a failure is always safe to keep
    } else if (releaseFreeDepth_ == 0) {
        releaseFreeCache_[k] = 1;                       // everything assumed along the way held
        for (const auto &p : releaseFreeProvisional_) releaseFreeCache_[p] = 1;
        releaseFreeProvisional_.clear();
    } else {
        releaseFreeProvisional_.push_back(k);           // stays "assumed" until the outermost result
    }
    if (releaseFreeDepth_ == 0 && !ok) {
        for (const auto &p : releaseFreeProvisional_) releaseFreeCache_.erase(p);  // work them out again later
        releaseFreeProvisional_.clear();
    }
    return ok;
}

bool CodeGen::releaseFreeStmt(Stmt &s, bool ctorSelf) const {
    if (auto *a = as<AssignStmt>(&s)) {
        if (!a->target) return false;
        RefKind k = refKind(a->target->type);
        if (k == RefKind::None) return true;
        if (a->isCompound) return false;
        // A constructor setting a field of the object it builds.
        if (auto *m = as<const MemberExpr>(a->target.get());
            ctorSelf && m && !m->optional && !m->bound && m->object && as<const SelfExpr>(m->object.get()))
            return true;
        // A string local (not a global) holds its own reference.
        if (k == RefKind::Str)
            if (auto *n = as<const NameExpr>(a->target.get()); n && n->resolvedGlobal.empty()) return true;
        return false;
    }
    if (auto *t = as<ThrowStmt>(&s)) {
        // grav_throw calls describe() (or message()) on the thrown object.
        const TypeRef &vt = t->value ? t->value->type : TypeRef();
        if (!vt.isNamed()) return true;
        const MethodInfo *mi = reg_->findMethod(vt.name, "describe");
        if (!mi) mi = reg_->findMethod(vt.name, "message");
        if (!mi) return true;                           // no message to compute
        if (auto *ne = as<const NewExpr>(t->value.get()))   // the exact class is known
            return releaseFreeMethod(reg_->findMethod(reg_->findMethodImpl(ne->className, mi->name), mi->name),
                                     ne->className);
        return releaseFreeOperator(vt.name, vt.name, mi->name);
    }
    if (as<TryStmt>(&s) || as<DeferStmt>(&s)) return false;
    if (auto *f = as<ForInStmt>(&s)) {
        switch (f->iterKind) {
            case ForInKind::Range: case ForInKind::Array: case ForInKind::Slice:
            case ForInKind::Bytes: case ForInKind::Chars:
                return true;
            case ForInKind::Object: {                   // calls its length/size and get/at methods
                const TypeRef &it = f->lo ? f->lo->type : TypeRef();
                if (!it.isNamed()) return false;
                return releaseFreeOperator(it.name, it.name, f->lenMethod) &&
                       releaseFreeOperator(it.name, it.name, f->getMethod);
            }
            default:
                return false;                           // iterators: hasNext()/next() and more
        }
    }
    return true;
}

bool CodeGen::releaseFreeNode(Expr &e, bool ctorSelf, const std::string &exactSelf) const {
    if (as<LambdaExpr>(&e) || as<AwaitExpr>(&e) || as<StructLiteralExpr>(&e)) return false;
    if (as<SuperExpr>(&e)) return ctorSelf;             // `super(...)` (checked as the call below)
    if (auto *ne = as<NewExpr>(&e)) return releaseFreeNew(ne->className, ne->ctorIndex);
    if (auto *ix = as<IndexExpr>(&e)) {
        if (ix->isSlice) return false;
        if (ix->overloadClass.empty()) return true;
        const TypeRef &bt = ix->base->type;
        return releaseFreeOperator(bt.isNamed() ? bt.name : "", ix->overloadClass, ix->overloadMethod);
    }
    if (auto *b = as<BinaryExpr>(&e); b && !b->overloadMethod.empty()) {
        const TypeRef &rt = (b->overloadSwap ? b->right : b->left)->type;
        return releaseFreeOperator(rt.isNamed() ? rt.name : "", b->overloadClass, b->overloadMethod);
    }
    if (auto *al = as<ArrayLiteralExpr>(&e)) {
        // only fixed arrays of plain values (a collection literal builds an object)
        return !al->built && al->type.isArray() && al->type.elem && refKind(*al->type.elem) == RefKind::None;
    }
    if (auto *cb = as<CBlockExpr>(&e)) return cBlockReleaseFree(cb->code);
    if (auto *c = as<CallExpr>(&e)) {
        if (c->kind == CallKind::Builtin) {
            if (c->targetName == "__restSize" || c->targetName == "__restEmpty") return true;
            // str() of a number, bool or string formats it; of anything else it may call toString().
            if (c->targetName == "str" && c->args.size() == 1) {
                RefKind k = refKind(c->args[0]->type);
                return k == RefKind::None || k == RefKind::Str;
            }
            return false;
        }
        if (c->kind == CallKind::SuperConstructor) {
            if (!ctorSelf) return false;
            const ClassInfo *pc = reg_->cls(c->ownerClass);
            if (!pc) return false;
            if (c->resolvedOverload < 0 || c->resolvedOverload >= static_cast<int>(pc->ctors.size()))
                return true;                            // the parent has no constructor body
            const ConstructorDecl *cd = pc->ctors[c->resolvedOverload];
            return cd && releaseFreeBody(cd, cd->body, true, exactSelf);
        }
        // `self.m(...)` on an object of a known class: that class's implementation.
        if (c->kind == CallKind::InstanceMethod && !c->ifaceDispatch && !exactSelf.empty())
            if (auto *mem = as<const MemberExpr>(c->callee.get());
                mem && !mem->optional && mem->object && as<const SelfExpr>(mem->object.get()))
                return releaseFreeMethod(
                    reg_->findMethod(reg_->findMethodImpl(exactSelf, c->methodName), c->methodName), exactSelf);
        return releaseFreeCall(*c);
    }
    return true;
}

// `new T(...)` creates an object nothing else can see: release-free when T (and
// every class it extends) has no destructor, it has a single line of bases, and
// its constructor chain is release-free for an object of exactly class T.
bool CodeGen::releaseFreeNew(const std::string &fq, int ctorIndex) const {
    const ClassInfo *ci = reg_->cls(fq);
    if (!ci || ci->isAbstract) return false;
    for (const ClassInfo *c = ci; c; c = c->baseClass.empty() ? nullptr : reg_->cls(c->baseClass)) {
        if (!c->extraBases.empty()) return false;
        if (c->destructor && c->destructor->present) return false;
        if (!c->baseClass.empty() && !reg_->cls(c->baseClass)) return false;
    }
    if (ctorIndex < 0 || ctorIndex >= static_cast<int>(ci->ctors.size())) return true;  // allocation only
    const ConstructorDecl *cd = ci->ctors[ctorIndex];
    return cd && releaseFreeBody(cd, cd->body, true, fq);
}

// A method reached without a CallExpr (an operator, a loop's length/get, the
// thrown object's describe): called directly on the receiver's static class, so
// it must not be overridden.
bool CodeGen::releaseFreeOperator(const std::string &recvType, const std::string &ownerClass,
                                  const std::string &method) const {
    if (method.empty()) return false;
    std::string recv = !recvType.empty() && reg_->isClass(recvType) ? recvType : ownerClass;
    if (!reg_->isClass(recv) || reg_->isOverridden(recv, method)) return false;
    return releaseFree(reg_->findMethod(reg_->findMethodImpl(recv, method), method));
}

bool CodeGen::releaseFreeCall(const CallExpr &call) const {
    if (call.kind == CallKind::StaticMethod) return releaseFree(reg_->findMethod(call.targetName, call.methodName));
    if (call.kind != CallKind::InstanceMethod || call.ifaceDispatch) return false;
    auto *mem = as<const MemberExpr>(call.callee.get());
    if (!mem) return false;
    std::string recv = mem->object->type.isNamed() && reg_->isClass(mem->object->type.name) ? mem->object->type.name : call.ownerClass;
    if (!reg_->isClass(recv) || reg_->isOverridden(recv, call.methodName)) return false;
    return releaseFree(reg_->findMethod(reg_->findMethodImpl(recv, call.methodName), call.methodName));
}

// Whether evaluating `e` can drop no reference (every part of it is release-free).
bool CodeGen::releaseFreeExpr(const Expr &e) const {
    bool ok = true;
    visitExpr(const_cast<Expr &>(e), [&](Expr &x) {
        if (ok && !releaseFreeNode(x, false, "")) ok = false;
    });
    return ok;
}

bool CodeGen::isRefProducer(const Expr &e) const {
    if (refKind(e.type) == RefKind::None) return false;
    if (as<const NewExpr>(&e)) return true;
    // `a + b` through a class's operator method is a call too.
    if (auto *b = as<const BinaryExpr>(&e); b && !b->overloadMethod.empty()) return true;
    // `obj[k]` through operator[] is a method call: its result is the caller's.
    if (auto *ix = as<const IndexExpr>(&e); ix && !ix->overloadClass.empty()) return true;
    if (auto *ix = as<const IndexExpr>(&e); ix && ix->isSlice && e.type.kind == TypeRef::Kind::String)
        return true; // a fresh string
    // A struct or fixed-array literal holds its own references (+1 each).
    if (refKind(e.type) == RefKind::Value &&
        (as<const StructLiteralExpr>(&e) || as<const ArrayLiteralExpr>(&e)))
        return true;
    if (auto *l = as<const LambdaExpr>(&e)) return !l->captures.empty();
    if (auto *m = as<const MemberExpr>(&e); m && m->bound) return isRefProducer(*m->bound);
    if (auto *a = as<const ArrayLiteralExpr>(&e); a && a->built) return isRefProducer(*a->built);
    if (auto *c = as<const CallExpr>(&e)) {
        if (c->kind == CallKind::Builtin) {
            if (c->targetName == "__retain") return true;
            if (c->targetName == "__unwrap") return false; // the operand, borrowed
            // Builtins returning strings hand back fresh or permanent strings,
            // except str(), which emitToString already makes borrowed.
            return refKind(e.type) == RefKind::Str && c->targetName != "str";
        }
        // A method returning its receiver borrowed hands back nothing new.
        if (c->kind == CallKind::InstanceMethod && !c->ifaceDispatch && returnsSelfBorrowed(c->ownerClass, c->methodName))
            return false;
        return true; // functions, methods, closures: the result is the caller's
    }
    if (refKind(e.type) == RefKind::Str) {
        // Inline C yields a fresh string or a permanent one (literal, static, C library).
        if (as<const CBlockExpr>(&e)) return true;
        if (auto *b = as<const BinaryExpr>(&e); b && b->stringConcat && b->overloadMethod.empty())
            return concatAllocates(e);
    }
    return false;
}

// Whether a `+` chain builds a new string (two or more pieces, or a formatted
// one); a single piece is just that piece.
bool CodeGen::concatAllocates(const Expr &e) const {
    std::vector<FmtPart> raw;
    flattenString(e, raw);
    int parts = 0;
    bool lastLit = false, formatted = false;
    for (const auto &p : raw) {
        if (p.literal) { if (!lastLit) parts++; lastLit = true; continue; }
        lastLit = false;
        parts++;
        if (p.conv != "%s") formatted = true;
    }
    return parts >= 2 || formatted;
}

bool CodeGen::exprMayAutorelease(const Expr *e) const {
    if (!e) return false;
    if (isRefProducer(*e)) return true;
    bool found = false;
    struct Walk {
        const CodeGen *g;
        bool &found;
        bool unstable = false; // a field/element/global reference read: held when ordered before a call
        void expr(const Expr *x) {
            if (!x || found) return;
            if (g->isRefProducer(*x)) { found = true; return; }
            if (g->isUnstableRef(*x)) unstable = true;
            if (auto *b = as<const BinaryExpr>(x)) { expr(b->left.get()); expr(b->right.get()); }
            else if (auto *u = as<const UnaryExpr>(x)) expr(u->operand.get());
            else if (auto *t = as<const TernaryExpr>(x)) { expr(t->cond.get()); expr(t->thenExpr.get()); expr(t->elseExpr.get()); }
            else if (auto *a = as<const AsExpr>(x)) expr(a->operand.get());
            else if (auto *i = as<const IsExpr>(x)) expr(i->operand.get());
            else if (auto *c = as<const CastExpr>(x)) expr(c->operand.get());
            else if (auto *co = as<const CoalesceExpr>(x)) { expr(co->left.get()); expr(co->right.get()); }
            else if (auto *ix = as<const IndexExpr>(x)) {
                expr(ix->base.get()); expr(ix->index.get());
                for (const auto &m : ix->more) expr(m.get());
            }
            else if (auto *m = as<const MemberExpr>(x)) {
                if (g->isWeakField(*m)) { found = true; return; } // a weak read is held on the list
                expr(m->object.get());
            }
            else if (auto *ar = as<const ArrayLiteralExpr>(x)) { for (const auto &el : ar->elements) expr(el.get()); }
            else if (auto *sl = as<const StructLiteralExpr>(x)) { for (const auto &f : sl->fields) expr(f.value.get()); }
            else if (auto *n = as<const NewExpr>(x)) {
                if (n->spreadLast && n->args.back()->copiedSpread) { found = true; return; } // (its block)
                for (const auto &a : n->args) { if (g->isUnstableRef(*a)) { found = true; return; } expr(a.get()); }
            } else if (auto *cl = as<const CallExpr>(x)) {
                if (cl->spreadLast && cl->args.back()->copiedSpread) { found = true; return; }
                // emitStable holds field/element/global arguments and receivers on the list
                if (auto *m = as<const MemberExpr>(cl->callee.get()); m && g->isUnstableRef(*m->object)) { found = true; return; }
                for (const auto &a : cl->args) if (g->isUnstableRef(*a)) { found = true; return; }
                expr(cl->callee.get());
                for (const auto &a : cl->args) expr(a.get());
            } else if (auto *aw = as<const AwaitExpr>(x)) expr(aw->operand.get());
            else if (auto *ad = as<const AddrOfExpr>(x)) expr(ad->operand.get());
            else if (auto *d = as<const DerefExpr>(x)) expr(d->operand.get());
            else if (auto *id = as<const IncDecExpr>(x)) expr(id->target.get());
            // lambda bodies are separate functions; literals and names produce nothing
        }
    } w{this, found};
    w.expr(e);
    return found || (w.unstable && exprMayCall(e));
}

bool CodeGen::exitSkipsDrain(const Block &b, bool under, bool loopExits) const {
    for (const auto &s : b.statements)
        if (exitSkipsDrainStmt(*s, under, loopExits)) return true;
    return false;
}

bool CodeGen::exitSkipsDrainStmt(const Stmt &s, bool under, bool loopExits) const {
    if (auto *x = as<const ReturnStmt>(&s)) return under || exprMayAutorelease(x->value.get());
    if (as<const BreakStmt>(&s) || as<const ContinueStmt>(&s)) return loopExits && under;
    bool here = under || stmtNeedsDrain(s);              // this statement drains only when it falls through
    if (auto *x = as<const BlockStmt>(&s)) return exitSkipsDrain(x->block, here, loopExits);
    if (auto *x = as<const IfStmt>(&s))
        return exitSkipsDrain(x->thenBlock, here, loopExits) ||
               (x->elseStmt && exitSkipsDrainStmt(*x->elseStmt, here, loopExits));
    if (auto *x = as<const WhileStmt>(&s)) return exitSkipsDrain(x->body, here, loopExits);
    if (auto *x = as<const DoWhileStmt>(&s)) return exitSkipsDrain(x->body, here, loopExits);
    if (auto *x = as<const ForStmt>(&s)) return exitSkipsDrain(x->body, here, loopExits);
    if (auto *x = as<const ForInStmt>(&s)) return exitSkipsDrain(x->body, here, loopExits);
    if (auto *x = as<const SwitchStmt>(&s)) {
        for (const auto &c : x->cases) if (exitSkipsDrain(c.body, here, loopExits)) return true;
        return exitSkipsDrain(x->defaultBody, here, loopExits);
    }
    if (auto *x = as<const TryStmt>(&s)) {
        if (exitSkipsDrain(x->tryBlock, here, loopExits) || exitSkipsDrain(x->finallyBlock, here, loopExits)) return true;
        for (const auto &c : x->catches) if (exitSkipsDrain(c.block, here, loopExits)) return true;
    }
    return false;
}

// Whether a statement's own expressions (not nested blocks, which drain their
// own statements) can put anything on the release list.
bool CodeGen::stmtNeedsDrain(const Stmt &s) const {
    if (auto *x = as<const LetStmt>(&s)) return exprMayAutorelease(x->init.get());
    if (auto *x = as<const AssignStmt>(&s))
        return exprMayAutorelease(x->target.get()) || exprMayAutorelease(x->value.get());
    if (auto *x = as<const ExprStmt>(&s)) return exprMayAutorelease(x->expr.get());
    if (auto *x = as<const IfStmt>(&s)) {
        if (exprMayAutorelease(x->cond.get())) return true;
        // `else if` conditions belong to this statement too
        for (const Stmt *e = x->elseStmt.get(); e;) {
            auto *ei = as<const IfStmt>(e);
            if (!ei) break;
            if (exprMayAutorelease(ei->cond.get())) return true;
            e = ei->elseStmt.get();
        }
        return false;
    }
    if (auto *x = as<const WhileStmt>(&s)) return exprMayAutorelease(x->cond.get());
    if (auto *x = as<const DoWhileStmt>(&s)) return exprMayAutorelease(x->cond.get());
    if (auto *x = as<const ForStmt>(&s))
        return (x->init && stmtNeedsDrain(*x->init)) || exprMayAutorelease(x->cond.get()) ||
               (x->update && stmtNeedsDrain(*x->update));
    if (auto *x = as<const ForInStmt>(&s))
        return exprMayAutorelease(x->lo.get()) || exprMayAutorelease(x->hi.get()) ||
               exprMayAutorelease(x->step.get());
    if (auto *x = as<const SwitchStmt>(&s)) return exprMayAutorelease(x->subject.get());
    if (auto *x = as<const ThrowStmt>(&s)) return exprMayAutorelease(x->value.get());
    return false;
}

std::string CodeGen::emitOwned(const Expr &e, const TypeRef &target) const {
    if (refKind(target) == RefKind::None || as<const NullLiteralExpr>(&e) ||
        as<const StringLiteralExpr>(&e)) // literals are permanent
        return emitAs(e, target);
    if (auto *cast = as<const AsExpr>(&e);
        cast && refKind(target) == RefKind::Str && as<const CBlockExpr>(cast->operand.get()) &&
        cast->operand->type.kind == TypeRef::Kind::String)
        return emitOwned(*cast->operand, target); // `%{ … %} as string`: take the C result over
    bool hoisted = !exprOverride_.empty() && exprOverride_.count(&e);
    if (!hoisted && isRefProducer(e)) {
        // The result is already +1: hand it over without the release list.
        const Expr *saved = ownedRoot_;
        ownedRoot_ = &e;
        std::string out = emitAs(e, target);
        ownedRoot_ = saved;
        return out;
    }
    return retainOf(target, emitAs(e, target));
}

std::string CodeGen::storeOwned(const std::string &slot, const TypeRef &slotType, const Expr &value) const {
    // Retain (or take over) the new value first, then release the old one: storing
    // a place's own value back must not free it in between.
    std::string ct = cTy(slotType);
    return "{ " + ct + "* __slot = &(" + slot + "); " + ct + " __new = " + emitOwned(value, slotType) +
           "; " + ct + " __old = *__slot; *__slot = __new; " + releaseOf(slotType, "__old") + " }";
}

void CodeGen::emitReleaseFields(const std::string &classFq) {
    std::string S = structName(classFq);
    std::string body;
    for (const auto &f : collectFields(classFq)) {
        if (refKind(f.type) == RefKind::None) continue;
        std::string m = "self->" + memberCName(f.name);
        if (f.isWeak) {
            body += "    { void* __v = (void*)" + m + "; " + m + " = 0; grav_weak_release(__v); }\n";
            continue;
        }
        // Clear the field before releasing: a cycle back to this object sees null.
        std::string zero = refKind(f.type) == RefKind::Str ? "\"\"" : refKind(f.type) == RefKind::Obj ? "0" : "(" + cTy(f.type) + "){0}";
        body += "    { " + cTy(f.type) + " __v = " + m + "; " + m + " = " + zero + "; " + releaseOf(f.type, "__v") + " }\n";
    }
    vtables_ += "static void " + mangle(classFq) + "__arc_fields(void* o) {\n";
    if (body.empty()) vtables_ += "    (void)o;\n";
    else vtables_ += "    " + S + "* self = (" + S + "*)o;\n" + body;
    vtables_ += "}\n";
}

namespace {
// The names of the locals the statements `from`.. of a block store into: assigned,
// changed inside, or whose address (or a part's) is taken.
//
// A struct or fixed array is passed as a copy that borrows the caller's
// references, so changing what is inside it (`p.name = ...`, `xs[0] += ...`,
// through any chain of struct fields and fixed-array elements, or through its
// address, as a struct method that assigns `self`'s fields does) changes the
// parameter too, which must first hold references of its own. The name at the
// root of such a chain ("" when the chain leaves values, e.g. through an
// object's field).
std::set<std::string> assignedNames(const Block &body, size_t from, const Registry &reg) {
    std::set<std::string> assigned;
    auto valueRoot = [&](const Expr *t) -> std::string {
        for (;;) {
            if (auto *m = as<const MemberExpr>(t); m && m->kind == MemberKind::InstanceField && m->object &&
                                                      m->object->type.isNamed() && reg.isStruct(m->object->type.name)) {
                t = m->object.get();
                continue;
            }
            if (auto *ix = as<const IndexExpr>(t); ix && ix->overloadClass.empty() && !ix->isSlice && ix->base &&
                                                   ix->base->type.kind == TypeRef::Kind::Array) {
                t = ix->base.get();
                continue;
            }
            break;
        }
        auto *n = as<const NameExpr>(t);
        return n && n->resolvedGlobal.empty() ? n->name : "";
    };
    // (A struct method is called with its receiver's address, and `&p.field` may
    // be written through: either way, an address taken inside the parameter.)
    auto onExpr = [&](Expr &e) {
        auto *a = as<const AddrOfExpr>(&e);
        if (!a || !a->operand) return;
        if (std::string r = valueRoot(a->operand.get()); !r.empty()) assigned.insert(r);
    };
    auto onStmt = [&](Stmt &s) {
        auto *a = as<const AssignStmt>(&s);
        if (!a) return;
        if (std::string r = valueRoot(a->target.get()); !r.empty()) assigned.insert(r);
    };
    for (size_t i = from; i < body.statements.size(); ++i)
        visitStmt(*body.statements[i], onStmt, onExpr);
    return assigned;
}
} // namespace

void CodeGen::ownAssignedParams(const Block &body, const std::vector<Param> &params) {
    // A parameter the body assigns to becomes an owning local for the body.
    std::set<std::string> assigned = assignedNames(body, 0, *reg_);
    for (const auto &p : params) {
        if (!assigned.count(p.name) || refKind(p.type) == RefKind::None || p.variadic) continue;
        const std::string &n = p.name;
        line(n + " = " + retainOf(p.type, n) + ";");
        bool reg = blockMayThrow(body);
        if (reg) line(unwindPush(p.type, n));
        cleanups_.push_back({Cleanup::Code, "", nullptr, ownedRelease(p.type, n, reg), "", n});
    }
}

// A borrowed reference handed to a call must stay alive for the call. Locals,
// parameters and `self` have an owner the call cannot change, and fresh results
// are on the release list; but a value read from a field, an element or a global
// could be released by the callee (`self.unlink(self.tail)` clearing `self.tail`),
// so it is held by an extra reference until the statement ends.
// A `weak` field of a class instance.
bool CodeGen::isWeakField(const MemberExpr &m) const {
    if (m.kind != MemberKind::InstanceField) return false;
    if (!m.object || !m.object->type.isNamed() || !reg_->isClass(m.object->type.name)) return false;
    const FieldInfo *f = reg_->findField(m.object->type.name, m.member);
    return f && f->isWeak;
}

bool CodeGen::isUnstableRef(const Expr &e) const {
    if (refKind(e.type) == RefKind::None) return false;
    if (auto *ix = as<const IndexExpr>(&e)) return ix->overloadClass.empty() && !ix->isSlice; // operator[] results and slices are fresh
    if (auto *m = as<const MemberExpr>(&e); m && m->bound) return false;
    if (as<const MemberExpr>(&e)) return !heldByReadonly(e);
    if (as<const DerefExpr>(&e)) return true;
    if (auto *n = as<const NameExpr>(&e)) return !n->resolvedGlobal.empty();
    if (auto *c = as<const CallExpr>(&e); c && c->kind == CallKind::Builtin && c->targetName == "__unwrap")
        return isUnstableRef(*c->args[0]);
    return false;
}

namespace {
// Calls `f(field, ofSelf)` for each struct field inline C may store into (an
// assignment, or its address taken); ofSelf: it is reached as `self->field`.
void eachStoredField(const std::string &code, const std::function<void(const std::string &, bool)> &f) {
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    for (size_t at = code.find_first_of(".>"); at != std::string::npos; at = code.find_first_of(".>", at + 1)) {
        if (code[at] == '>' && (at == 0 || code[at - 1] != '-')) continue;
        size_t b = at + 1;
        while (b < code.size() && std::isspace((unsigned char)code[b])) ++b;
        size_t end = b;
        while (end < code.size() && word(code[end])) ++end;
        if (end == b || std::isdigit((unsigned char)code[b])) continue;
        size_t r = end;
        while (r < code.size() && (std::isspace((unsigned char)code[r]) || code[r] == ')')) ++r;
        bool stored = r < code.size() && code[r] == '=' && (r + 1 >= code.size() || code[r + 1] != '=');
        size_t o = code[at] == '.' ? at : at - 1;       // where the object's own text ends
        if (!stored) {
            // The start of the access path (`&self->a.field`, `&((T*)x)->field`).
            size_t s = o;
            while (s > 0 && (word(code[s - 1]) || std::strchr(".->()* \t\n[]", code[s - 1]))) --s;
            stored = s > 0 && code[s - 1] == '&' && !(s > 1 && code[s - 2] == '&');
        }
        if (stored)
            f(code.substr(b, end - b), o >= 4 && code.compare(o - 4, 4, "self") == 0 && (o == 4 || !word(code[o - 5])));
    }
}
} // namespace

// What can take away what a readonly field holds, besides its object's end: worked
// out once for the whole program, the first time a readonly field is asked about.
void CodeGen::scanReadonly() const {
    if (readonlyScanned_) return;
    readonlyScanned_ = true;
    std::unordered_map<std::string, std::vector<const FieldInfo *>> fields; // those that hold references, by C name
    for (const auto &[name, ci] : reg_->allClasses())
        for (const auto &f : ci.fields)
            if (f.isReadonly && refKind(f.type) != RefKind::None) fields[memberCName(f.name)].push_back(&f);
    if (fields.empty()) return;
    auto readonlyField = [&](const Expr *t) -> std::string {
        auto *m = as<const MemberExpr>(t);
        if (!m || m->kind != MemberKind::InstanceField || !m->object || !m->object->type.isNamed()) return "";
        const FieldInfo *f = reg_->findField(m->object->type.name, m->member);
        return f && f->isReadonly ? f->definingClass + "." + f->name : "";
    };
    std::set<std::string> freed;
    // Inline C in class `in` ("" outside one). `self->f` is a field of that class; any
    // other `x->f` may be a field of any class the code can know: the library's C knows
    // only the library's classes, a program's or package's knows them all.
    std::string in;
    bool stdCode = false;
    auto isStd = [](const std::string &fq) { return fq.rfind("std.", 0) == 0; };
    auto cCode = [&](const std::string &code) {
        eachStoredField(code, [&](const std::string &name, bool ofSelf) {
            ofSelf = ofSelf && !in.empty();             // (a C function's own `self` may be anything)
            auto it = fields.find(name);
            if (it == fields.end()) return;
            for (const FieldInfo *f : it->second) {
                const FieldInfo *own = ofSelf ? reg_->findField(in, f->name) : nullptr;
                if (ofSelf ? own && own->definingClass == f->definingClass : !stdCode || isStd(f->definingClass))
                    readonlyLoose_.insert(f->definingClass + "." + f->name);
            }
        });
    };
    auto onExpr = [&](Expr &e) {
        if (auto *a = as<const AddrOfExpr>(&e)) {
            if (std::string f = readonlyField(a->operand.get()); !f.empty()) readonlyLoose_.insert(f);
        } else if (auto *cb = as<const CBlockExpr>(&e)) {
            cCode(cb->code);
        } else if (auto *c = as<const CallExpr>(&e);
                   c && c->kind == CallKind::Builtin && c->targetName == "free" && c->args.size() == 1 &&
                   c->args[0]->type.isNamed()) {
            freed.insert(c->args[0]->type.name);
        }
    };
    // A constructor may assign the readonly fields of any object of its class.
    auto onStmt = [&](Stmt &s) {
        auto *a = as<const AssignStmt>(&s);
        if (!a) return;
        auto *m = as<const MemberExpr>(a->target.get());
        if (!m || !m->object || as<const SelfExpr>(m->object.get())) return;
        if (std::string f = readonlyField(m); !f.empty()) readonlyLoose_.insert(f);
    };
    auto block = [&](const Block &b) {
        for (const auto &st : b.statements) visitStmt(*st, onStmt, onExpr);
    };
    std::set<std::string> stdFiles; // (a top-level block has no name to say whose it is: its file does)
    for (const auto &d : program_->decls)
        if (d->line > 0 && isStd(d->fqName)) stdFiles.insert(origin(d->line).file);
    stdFiles.erase("<unknown>");
    for (const auto &d : program_->decls) {
        in = as<const ClassDecl>(d.get()) ? d->fqName : "";
        auto *cb = as<const CBlockDecl>(d.get());
        stdCode = cb ? stdFiles.count(origin(d->line).file) != 0 : isStd(d->fqName);
        if (cb) cCode(cb->code);
        else if (auto *fn = as<const FunctionDecl>(d.get())) block(fn->body);
        else if (auto *t = as<const TestDecl>(d.get())) block(t->body);
        else if (auto *g = as<const GlobalVarDecl>(d.get())) { if (g->init) visitExpr(*g->init, onExpr); }
        else if (auto *c = as<const ClassDecl>(d.get())) {
            block(c->constructor.body);
            for (const auto &x : c->extraCtors) block(x.body);
            block(c->destructor.body);
            for (const auto &m : c->methods) block(m.body);
            for (const auto &sf : c->staticFields) if (sf.init) visitExpr(*sf.init, onExpr);
        }
    }
    // `free(x)` empties an object of x's class or of one under it, which is also an
    // object of every class above that one.
    std::function<void(const std::string &, std::set<std::string> &)> above = [&](const std::string &c, std::set<std::string> &out) {
        if (c.empty() || !out.insert(c).second) return;
        const ClassInfo *ci = reg_->cls(c);
        if (!ci) return;
        above(ci->baseClass, out);
        for (const auto &b : ci->extraBases) above(b, out);
    };
    if (freed.empty()) return;
    for (const auto &[name, ci] : reg_->allClasses()) {
        (void)ci;
        std::set<std::string> line;
        above(name, line);
        for (const auto &c : line)
            if (freed.count(c)) { emptiable_.insert(line.begin(), line.end()); break; }
    }
}

// Whether `e` reads `self.a` (or `self.a.b`...) through readonly fields only, each
// of an object, so that what it reads stays alive for as long as `self` does:
//  - `self` is alive while its method runs: a caller holds the receiver (a local,
//    the release list, or a hold of its own; see emitStable), or holds the object
//    whose readonly field it read it from, and so on up to one that is held;
//  - the field counts one reference, taken by the constructor and given back when
//    the object ends. Nothing replaces it in between: the checker refuses it
//    outside the constructor, and scanReadonly finds the ways round that (a
//    constructor storing into another object's field, an address taken, inline C);
//    reflection can store into it, so classes it knows are left out;
//  - `free(x)` gives an object's references back while others still hold it, so
//    classes whose objects some `free` in the program may reach are left out;
//  - the cycle collector frees only what no counted reference from outside
//    reaches, and `self` has one, or is reached from an object that has.
// A struct or fixed array can change inside a readonly field, and a weak field
// holds nothing: neither counts.
bool CodeGen::heldByReadonly(const Expr &e) const {
    if (as<const SelfExpr>(&e)) return refKind(e.type) == RefKind::Obj;
    auto *m = as<const MemberExpr>(&e);
    if (!m || m->bound || m->optional || m->kind != MemberKind::InstanceField || !m->object) return false;
    RefKind k = refKind(e.type);
    if (k != RefKind::Obj && k != RefKind::Iface && k != RefKind::Str && k != RefKind::Fn && k != RefKind::Any) return false;
    const TypeRef &ot = m->object->type;
    if (!ot.isNamed() || !reg_->isClass(ot.name)) return false;
    const FieldInfo *f = reg_->findField(ot.name, m->member);
    if (!f || !f->isReadonly || f->isWeak || !heldByReadonly(*m->object)) return false;
    scanReadonly();
    return !readonlyLoose_.count(f->definingClass + "." + f->name) && !emptiable_.count(ot.name) && !reflected(ot.name);
}

// `let k = destructured__3.first` (what `let (k, v) = ...` and `for ((k, v) in m)`
// become): the hidden local cannot be named in a program, is declared before `k` in
// the same scope or around it, and holds the value until after `k` is gone. A name
// that the rest of the block stores into needs a reference of its own.
bool CodeGen::borrowsHidden(const LetStmt &s) const {
    const Expr *e = s.init.get();
    while (auto *m = as<const MemberExpr>(e)) {
        if (m->bound || m->optional || m->kind != MemberKind::InstanceField || !m->object ||
            !m->object->type.isNamed() || !reg_->isStruct(m->object->type.name))
            return false;
        e = m->object.get();
    }
    auto *n = as<const NameExpr>(e);
    if (!n || !n->resolvedGlobal.empty() || n->name.rfind("destructured__", 0) != 0) return false;
    if (refKind(n->type) != RefKind::Value || !(s.resolvedType == s.init->type)) return false;
    if (!curBlock_ || curStmt_ >= curBlock_->statements.size() || curBlock_->statements[curStmt_].get() != &s) return false;
    return !assignedNames(*curBlock_, curStmt_ + 1, *reg_).count(s.name);
}

std::string CodeGen::emitStable(const Expr &e, const TypeRef &t) const {
    std::string v = emitAs(e, t);
    if (refKind(t) == RefKind::None || !isUnstableRef(e)) return v;
    if (!exprOverride_.empty() && exprOverride_.count(&e)) return v;
    return autoreleaseOf(t, retainOf(t, v));
}

// At the natural end of a body: the function-level cleanups (owned parameters)
// that a `return` would have run.
void CodeGen::emitBodyEndCleanups() {
    for (size_t i = cleanups_.size(); i-- > 0;)
        if (cleanups_[i].kind == Cleanup::Code) line(cleanups_[i].code);
    if (!fnPoolMark_.empty()) line("grav_pool_drain(" + fnPoolMark_ + ");");
}

// ---------------------------------------------------------------------------
// Escape analysis: stack-promote non-escaping `new` objects.
// ---------------------------------------------------------------------------
namespace {
// Whether `name` appears as a whole identifier token in C `code`.
bool tokenIn(const std::string &code, const std::string &name) {
    if (name.empty()) return false;
    for (size_t pos = 0; (pos = code.find(name, pos)) != std::string::npos; pos += name.size()) {
        bool lb = pos == 0 || !(std::isalnum((unsigned char)code[pos - 1]) || code[pos - 1] == '_');
        size_t end = pos + name.size();
        bool rb = end >= code.size() || !(std::isalnum((unsigned char)code[end]) || code[end] == '_');
        if (lb && rb) return true;
    }
    return false;
}
} // namespace

bool CodeGen::refEscapesImpl(const Block *body, const Expr *root,
                             const std::function<bool(const Expr &)> &isRef,
                             const std::string &refName) const {
    // Inline C can name a reference (self or a local) in text we cannot see as
    // an expression. An anonymous temporary (empty refName) cannot be named.
    if (!refName.empty()) {
        bool cMention = false;
        auto scanC = [&](Expr &e) {
            if (auto *cb = as<const CBlockExpr>(&e))
                if (tokenIn(cb->code, refName)) cMention = true;
        };
        if (body) visitBlockExprs(const_cast<Block &>(*body), scanC);
        else if (root) visitExpr(const_cast<Expr &>(*root), scanC);
        if (cMention) return true;
    }

    struct Scan {
        const CodeGen *g;
        const std::function<bool(const Expr &)> &isRef;
        bool escaped = false;
        bool hasRef(const Expr *e) { // the reference appears anywhere under e
            if (!e) return false;
            bool found = false;
            visitExpr(const_cast<Expr &>(*e), [&](Expr &s) { if (isRef(s)) found = true; });
            return found;
        }
        // Whether passing the reference as argument `j` of call `c` keeps it
        // (the callee's parameter does not escape). Conservative: only when the
        // callee is a statically-known, non-virtual function/method whose
        // arguments map one-to-one to its parameters (no spread, variadic or
        // defaulted call), otherwise the argument is treated as escaping.
        bool argBorrowed(const CallExpr *c, size_t j) {
            if (c->spreadLast) return false;
            const std::vector<Param> *params = nullptr;
            const Block *body = nullptr;
            if (c->kind == CallKind::FreeFunction) {
                for (const auto &fi : g->reg_->funcOverloads(c->targetName))
                    if (fi.overloadIndex == c->resolvedOverload && fi.decl) {
                        params = &fi.decl->params;
                        body = &fi.decl->body;
                        break;
                    }
            } else if (c->kind == CallKind::StaticMethod || c->kind == CallKind::SuperMethod ||
                       (c->kind == CallKind::InstanceMethod && !c->ifaceDispatch &&
                        !g->reg_->isOverridden(c->ownerClass, c->methodName))) {
                const MethodInfo *mi = g->reg_->findMethod(c->ownerClass, c->methodName);
                if (mi && mi->decl && mi->hasBody && !mi->stub) {
                    params = &mi->decl->params;
                    body = &mi->decl->body;
                }
            }
            if (!params || !body) return false;
            if (params->size() != c->args.size()) return false; // defaults/variadic/mismatch
            if (j >= params->size() || (*params)[j].variadic) return false;
            return !g->paramEscapes(*body, (*params)[j].name);
        }
        void scanArgs(const CallExpr *c) {
            for (size_t j = 0; j < c->args.size() && !escaped; ++j) {
                const Expr *a = c->args[j].get();
                if (a && isRef(*a)) {
                    if (!argBorrowed(c, j)) escaped = true;
                } else
                    expr(a);
            }
        }
        void expr(const Expr *e) {
            if (!e || escaped) return;
            if (isRef(*e)) { escaped = true; return; } // used bare, in an unrecognised position
            if (auto *m = as<const MemberExpr>(e)) {
                if (m->object && isRef(*m->object)) {
                    // `ref.member`: a method taken as a value captures the reference.
                    if (m->bound || m->kind == MemberKind::MethodRef) escaped = true;
                    return; // plain field access: the reference itself does not leave
                }
                expr(m->object.get());
                return;
            }
            if (auto *c = as<const CallExpr>(e)) {
                if (c->kind == CallKind::SuperMethod) {
                    // super.method(args): the base method runs on self (borrowed);
                    // escapes only if that base method lets self escape.
                    const MethodInfo *mi = g->reg_->findMethod(c->ownerClass, c->methodName);
                    if (!mi || g->selfEscapes(mi)) { escaped = true; return; }
                    scanArgs(c);
                    return;
                }
                if (c->kind == CallKind::SuperConstructor) {
                    // super(args): the base constructor runs on self; its own
                    // self-escape is covered by ctorEscapesSelf walking the chain.
                    scanArgs(c);
                    return;
                }
                if (auto *mm = as<const MemberExpr>(c->callee.get()); mm && mm->object && isRef(*mm->object)) {
                    // `ref.method(args)`: safe when the method does not let `self`
                    // escape. selfEscapes being false also guarantees the result is
                    // not `self` (nor aliased to it), so even a reference result —
                    // e.g. a field getter — does not let the reference leave.
                    if (c->kind != CallKind::InstanceMethod || c->ifaceDispatch) { escaped = true; return; }
                    const MethodInfo *mi = g->reg_->findMethod(c->ownerClass, c->methodName);
                    if (!mi || g->selfEscapes(mi)) { escaped = true; return; }
                    scanArgs(c);
                    return;
                }
                expr(c->callee.get());
                scanArgs(c);
                return;
            }
            if (auto *b = as<const BinaryExpr>(e)) {
                // A pointer comparison reads the reference without letting it leave.
                if ((b->op == BinaryOp::Eq || b->op == BinaryOp::NotEq) && b->overloadMethod.empty()) {
                    if (!(b->left && isRef(*b->left))) expr(b->left.get());
                    if (!(b->right && isRef(*b->right))) expr(b->right.get());
                    return;
                }
                expr(b->left.get());
                expr(b->right.get());
                return;
            }
            if (auto *n = as<const NewExpr>(e)) {
                // `new T(args)`: the arguments are evaluated and passed to the
                // constructor. A field read such as `self.x` passes a value and does
                // not let the reference leave; a bare reference argument is treated as
                // escaping by the isRef check in expr(). Recursing over every argument
                // (NewExpr has no other sub-expressions) keeps nested field reads safe
                // instead of conservatively flagging the whole `new` as an escape.
                for (const auto &a : n->args) expr(a.get());
                return;
            }
            if (auto *sl = as<const StructLiteralExpr>(e)) {
                // `Point { x: self.a, ... }`: a value aggregate. Like a constructor
                // call, its field initialisers are the only sub-expressions, and a
                // field read among them passes a value, not the reference. Recurse so
                // `self.a` stays safe while a bare reference field value still escapes.
                for (const auto &f : sl->fields) expr(f.value.get());
                return;
            }
            // Anything else: if the reference is anywhere inside, call it an escape.
            // (Array literals are deliberately not special-cased: in this language
            // they always lower to a heap collection whose element construction can
            // capture a reference through a closure that is not reachable from the
            // literal's `elements`, so the whole-expression check is the safe choice.)
            if (hasRef(e)) escaped = true;
        }
        void stmt(const Stmt *s) {
            if (!s || escaped) return;
            if (auto *x = as<const LetStmt>(s)) expr(x->init.get());
            else if (auto *x = as<const AssignStmt>(s)) { expr(x->target.get()); expr(x->value.get()); }
            else if (auto *x = as<const ExprStmt>(s)) expr(x->expr.get());
            else if (auto *x = as<const ReturnStmt>(s)) expr(x->value.get());
            else if (auto *x = as<const ThrowStmt>(s)) expr(x->value.get());
            else if (auto *x = as<const IfStmt>(s)) { expr(x->cond.get()); block(x->thenBlock); stmt(x->elseStmt.get()); }
            else if (auto *x = as<const WhileStmt>(s)) { expr(x->cond.get()); block(x->body); }
            else if (auto *x = as<const DoWhileStmt>(s)) { expr(x->cond.get()); block(x->body); }
            else if (auto *x = as<const ForStmt>(s)) { stmt(x->init.get()); expr(x->cond.get()); stmt(x->update.get()); block(x->body); }
            else if (auto *x = as<const ForInStmt>(s)) { expr(x->lo.get()); expr(x->hi.get()); expr(x->step.get()); block(x->body); }
            else if (auto *x = as<const BlockStmt>(s)) block(x->block);
            else if (auto *x = as<const SwitchStmt>(s)) {
                expr(x->subject.get());
                for (const auto &c : x->cases) block(c.body);
                block(x->defaultBody);
            } else if (auto *x = as<const TryStmt>(s)) {
                block(x->tryBlock);
                for (const auto &c : x->catches) block(c.block);
                block(x->finallyBlock);
            } else if (auto *x = as<const DeferStmt>(s)) block(x->body);
            else {
                // Unknown statement kind: be safe — any appearance is an escape.
                visitStmt(const_cast<Stmt &>(*s), [](Stmt &) {}, [&](Expr &ex) { if (isRef(ex)) escaped = true; });
            }
        }
        void block(const Block &b) {
            for (const auto &s : b.statements) { stmt(s.get()); if (escaped) return; }
        }
    } sc{this, isRef};
    if (body) sc.block(*body);
    else if (root) sc.expr(root);
    return sc.escaped;
}

bool CodeGen::refEscapes(const Block &body, const std::function<bool(const Expr &)> &isRef,
                         const std::string &refName) const {
    return refEscapesImpl(&body, nullptr, isRef, refName);
}

bool CodeGen::refEscapesExpr(const Expr &root, const std::function<bool(const Expr &)> &isRef,
                             const std::string &refName) const {
    return refEscapesImpl(nullptr, &root, isRef, refName);
}

bool CodeGen::selfEscapes(const MethodInfo *mi) const {
    if (!mi || mi->isStatic || mi->isAbstract || !mi->decl || !mi->hasBody || mi->stub) return true;
    if (auto it = selfEscapeCache_.find(mi); it != selfEscapeCache_.end())
        return it->second == 1; // 2 (no) or 3 (in progress): assume non-escaping for now
    selfEscapeCache_[mi] = 3;
    bool esc = refEscapes(
        mi->decl->body, [](const Expr &e) { return as<const SelfExpr>(&e) != nullptr; }, "self");
    selfEscapeCache_[mi] = esc ? 1 : 2;
    return esc;
}

bool CodeGen::classStackDisposable(const std::string &fq) const {
    const ClassInfo *ci = reg_->cls(fq);
    if (!ci || ci->isAbstract || !ci->extraBases.empty()) return false;
    // A promoted instance can never be part of a cycle (nothing heap can point
    // back at stack storage without the object escaping), so owning references
    // and a destructor are fine: scope-end disposes with grav_free_obj. Unless a
    // destructor in its chain stores or captures `self` (a pool, a registry): the
    // stack storage would outlive its frame there.
    for (const ClassInfo *c = ci; c; c = c->baseClass.empty() ? nullptr : reg_->cls(c->baseClass))
        if (c->destructor &&
            refEscapes(c->destructor->body, [](const Expr &e) { return as<const SelfExpr>(&e) != nullptr; }, "self"))
            return false;
    return !classStackTrivial(fq); // the trivial (no refs, no dtor) case is the fast path
}

bool CodeGen::classCarriesVt(const std::string &fq) const {
    const ClassInfo *ci = reg_->cls(fq);
    if (!ci) return false;
    if (!ci->baseClass.empty()) return true;     // has an ancestor: share the tree's layout
    for (const auto &eb : ci->extraBases)
        if (!eb.empty()) return true;
    // Owns a method that is actually dispatched through a vtable. A method no
    // subclass overrides is always called directly, so it needs no table pointer.
    for (const auto &slot : ci->slots)
        if (reg_->isOverridden(slot.slotOwner, slot.name)) return true;
    if (!baseClassesComputed_) {                 // every class that is a base of some class
        baseClassesComputed_ = true;
        for (const auto &[name, info] : reg_->allClasses()) {
            if (!info.baseClass.empty()) baseClasses_.insert(info.baseClass);
            for (const auto &eb : info.extraBases)
                if (!eb.empty()) baseClasses_.insert(eb);
        }
    }
    return baseClasses_.count(fq) != 0;          // is a base: a derived class may carry __vt
}

bool CodeGen::classBiasable(const std::string &fq) const {
    if (!weakableComputed_) {
        weakableComputed_ = true;
        // Every type that some `weak` field (in a class or a struct) declares as its
        // target. A weak field is always a reference to a class or interface type.
        std::vector<std::string> targets;
        auto scan = [&](const std::vector<FieldInfo> &fields) {
            for (const auto &f : fields) {
                if (!f.isWeak) continue;
                if (f.type.isNamed() && (reg_->isClass(f.type.name) || reg_->isInterface(f.type.name)))
                    targets.push_back(f.type.name);
                else
                    biasingDisabled_ = true; // can't resolve a weak target: give up biasing
            }
        };
        for (const auto &[name, ci] : reg_->allClasses()) scan(ci.fields);
        for (const auto &[name, si] : reg_->allStructs()) scan(si.fields);
        if (!biasingDisabled_) {
            // A class is weakable if it is (or derives from, or implements) any
            // weak-field target type: then a weak reference can point at its
            // instances, so they must stay off the owner fast path.
            for (const auto &[name, ci] : reg_->allClasses()) {
                (void)ci;
                for (const auto &t : targets) {
                    if (reg_->isSubclass(name, t) ||
                        (reg_->isInterface(t) && reg_->classImplements(name, t))) {
                        weakableClasses_.insert(name);
                        break;
                    }
                }
            }
        }
    }
    if (biasingDisabled_) return false;
    return weakableClasses_.count(fq) == 0;
}

bool CodeGen::paramEscapes(const Block &body, const std::string &paramName) const {
    std::string key = std::to_string(reinterpret_cast<uintptr_t>(&body)) + "#" + paramName;
    if (auto it = paramEscapeCache_.find(key); it != paramEscapeCache_.end()) return it->second == 1;
    paramEscapeCache_[key] = 3; // in progress: assume non-escaping to break recursion
    bool esc = refEscapes(
        body,
        [&](const Expr &e) {
            auto *n = as<const NameExpr>(&e);
            return n && n->name == paramName && n->resolvedGlobal.empty();
        },
        paramName);
    paramEscapeCache_[key] = esc ? 1 : 2;
    return esc;
}

bool CodeGen::ctorEscapesSelf(const ClassInfo *ci, int ctorIndex) const {
    if (!ci) return true;
    if (!ci->extraBases.empty()) return true; // multiple inheritance: not handled
    // The base constructor(s) run on self too (explicit or implicit super). Which
    // overload runs depends on the super call; be conservative across all of them.
    if (!ci->baseClass.empty()) {
        const ClassInfo *b = reg_->cls(ci->baseClass);
        if (!b) return true;
        if (b->ctors.empty()) { if (ctorEscapesSelf(b, -1)) return true; }
        else
            for (int i = 0; i < static_cast<int>(b->ctors.size()); ++i)
                if (ctorEscapesSelf(b, i)) return true;
    }
    if (ctorIndex < 0 || ctorIndex >= static_cast<int>(ci->ctors.size())) return false; // no body
    const ConstructorDecl *cd = ci->ctors[ctorIndex];
    if (!cd) return false;
    return refEscapes(
        cd->body, [](const Expr &e) { return as<const SelfExpr>(&e) != nullptr; }, "self");
}

bool CodeGen::classStackTrivial(const std::string &fq) const {
    if (auto it = classTrivialCache_.find(fq); it != classTrivialCache_.end()) return it->second == 1;
    classTrivialCache_[fq] = 2;
    bool ok = false;
    const ClassInfo *ci = reg_->cls(fq);
    if (ci && !ci->isAbstract && ci->extraBases.empty() && reg_->findDestructor(fq).empty()) {
        ok = true;
        for (const auto &f : collectFields(fq)) // whole chain, inherited fields included
            if (refKind(f.type) != RefKind::None) { ok = false; break; }
    }
    classTrivialCache_[fq] = ok ? 1 : 2;
    return ok;
}

void CodeGen::planStackPromotion(const Block &body) {
    stackPromote_.clear();
    stackDispose_.clear();
    std::vector<const LetStmt *> candidates;
    std::function<void(const Stmt *)> walk;
    std::function<void(const Block &)> walkB = [&](const Block &b) {
        for (const auto &s : b.statements) walk(s.get());
    };
    walk = [&](const Stmt *s) {
        if (!s) return;
        if (auto *x = as<const LetStmt>(s)) {
            if (auto *ne = as<const NewExpr>(x->init.get())) {
                const ClassInfo *ci = reg_->cls(ne->className);
                bool hasInit = ci && ne->ctorIndex >= 0 && ne->ctorIndex < static_cast<int>(ci->ctors.size());
                // With a base class, the base is only constructed when the derived
                // `_init` (which chains through super) runs; require it.
                bool baseOk = !ci || ci->baseClass.empty() || hasInit;
                if (!x->quietUnused && refKind(x->resolvedType) == RefKind::Obj &&
                    x->resolvedType.isNamed() && x->resolvedType.name == ne->className &&
                    !volatileNames_.count(x->name) && baseOk &&
                    (classStackTrivial(ne->className) || classStackDisposable(ne->className)) &&
                    !ctorEscapesSelf(ci, ne->ctorIndex))
                    candidates.push_back(x);
            }
        }
        // Recurse into nested blocks, but not into lambda bodies (their own units).
        if (auto *x = as<const BlockStmt>(s)) walkB(x->block);
        else if (auto *x = as<const IfStmt>(s)) { walkB(x->thenBlock); walk(x->elseStmt.get()); }
        else if (auto *x = as<const WhileStmt>(s)) walkB(x->body);
        else if (auto *x = as<const DoWhileStmt>(s)) walkB(x->body);
        else if (auto *x = as<const ForStmt>(s)) walkB(x->body);
        else if (auto *x = as<const ForInStmt>(s)) walkB(x->body);
        else if (auto *x = as<const SwitchStmt>(s)) {
            for (const auto &c : x->cases) walkB(c.body);
            walkB(x->defaultBody);
        } else if (auto *x = as<const TryStmt>(s)) {
            walkB(x->tryBlock);
            for (const auto &c : x->catches) walkB(c.block);
            walkB(x->finallyBlock);
        } else if (auto *x = as<const DeferStmt>(s)) walkB(x->body);
    };
    walkB(body);
    for (const LetStmt *cand : candidates) {
        const std::string nm = cand->name;
        auto isLocal = [&](const Expr &e) {
            auto *n = as<const NameExpr>(&e);
            return n && n->name == nm && n->resolvedGlobal.empty();
        };
        if (!refEscapes(body, isLocal, nm)) {
            auto *ne = static_cast<const NewExpr *>(cand->init.get());
            if (classStackTrivial(ne->className)) stackPromote_.insert(cand);
            else stackDispose_.insert(cand);
        }
    }
}

void CodeGen::planStackTemps(const Expr *root) {
    stackTemp_.clear();
    if (!root) return;
    // Candidate `new T(...)` temporaries anywhere under `root` except `root`
    // itself (a bare new as a statement's whole value is handled by that
    // statement, e.g. the LetStmt stack path). Temporaries have no cleanup, so
    // promotion is limited to trivial classes (no base-only, no destructor, no
    // reference fields); the storage is reclaimed with the enclosing C block.
    std::vector<const NewExpr *> cands;
    visitExpr(const_cast<Expr &>(*root), [&](Expr &e) {
        if (auto *ne = as<const NewExpr>(&e))
            if (static_cast<const Expr *>(ne) != root) cands.push_back(ne);
    });
    for (const NewExpr *ne : cands) {
        const ClassInfo *ci = reg_->cls(ne->className);
        bool hasInit = ci && ne->ctorIndex >= 0 && ne->ctorIndex < static_cast<int>(ci->ctors.size());
        bool baseOk = !ci || ci->baseClass.empty() || hasInit;
        if (!baseOk || !classStackTrivial(ne->className) || ctorEscapesSelf(ci, ne->ctorIndex))
            continue;
        // Must not escape the expression that creates it. refEscapesExpr also
        // rejects a temporary captured by a lambda or named in inline C.
        if (!refEscapesExpr(*root, [&](const Expr &e) { return &e == static_cast<const Expr *>(ne); }, ""))
            stackTemp_[ne] = "__stk" + std::to_string(stackCounter_++);
    }
}

} // namespace grav
