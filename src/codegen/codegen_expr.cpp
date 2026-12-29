#include "common/stack_guard.h"
#include "codegen/codegen.h"

#include <cstdio>

#include "codegen/mangle.h"

namespace grav {

// Lowers a cast to a primitive target (`as T` and `(T)x`). Integer/float targets
// spell out the full C type so widths are preserved; binary<->string convert
// through the runtime helpers.
std::string CodeGen::emitPrimCast(const TypeRef &target, const Expr &operand,
                                  const std::string &inner) const {
    switch (target.kind) {
        case TypeRef::Kind::Int:
        case TypeRef::Kind::Float:
            return "((" + cTy(target) + ")(" + inner + "))";
        case TypeRef::Kind::Bool:
            return "((" + inner + ") != 0)";
        case TypeRef::Kind::Binary:
            return operand.type.kind == TypeRef::Kind::String
                       ? "grav_bytes_from_str(" + inner + ")"
                       : inner;
        case TypeRef::Kind::String:
            return operand.type.isBinary() ? "grav_bytes_to_str(" + inner + ")" : inner;
        default:
            return inner;
    }
}

std::string CodeGen::escapeC(const std::string &s) {
    std::string out;
    // A C1 control, a line or paragraph separator or a bidirectional control goes
    // into the C source as octal too (the C compiler warns about raw bidi controls).
    int octal = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        auto u = [&](size_t k) { return i + k < s.size() ? static_cast<unsigned char>(s[i + k]) : 0u; };
        if (octal == 0) {
            if (u(0) == 0xC2 && u(1) >= 0x80 && u(1) < 0xA0) octal = 2;
            else if (u(0) == 0xE2 && ((u(1) == 0x80 && u(2) >= 0xA8 && u(2) <= 0xAE) || (u(1) == 0x81 && u(2) >= 0xA6 && u(2) <= 0xA9))) octal = 3;
        }
        if (octal > 0) {
            char buf[8];
            snprintf(buf, sizeof buf, "\\%03o", static_cast<unsigned char>(c));
            out += buf;
            octal--;
            continue;
        }
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            // `??` followed by = ( / ) ' < ! > - is a C trigraph: escape the second `?`.
            case '?': out += !out.empty() && out.back() == '?' ? "\\?" : "?"; break;
            default:
                // Other control bytes (e.g. from `\0`/`\x01`) as fixed 3-digit octal,
                // which cannot run into a following digit the way `\x` escapes do.
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
                    char buf[8];
                    snprintf(buf, sizeof buf, "\\%03o", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
                break;
        }
    }
    return out;
}

std::string CodeGen::boxAny(const Expr &e) const { return boxAnyC(emitExpr(e), e.type); }

std::string CodeGen::boxAnyC(const std::string &v, const TypeRef &t) const {
    if (t.isNullable()) { // null or the boxed value
        bool str = t.elem->kind == TypeRef::Kind::String;
        return "({ " + cTy(t) + " grav_bx_ = " + v + "; " + (str ? "grav_bx_" : "grav_bx_.has") + " ? " +
               boxAnyC(str ? "grav_bx_" : "grav_bx_.v", *t.elem) + " : grav_any_null(); })";
    }
    switch (t.kind) {
        case TypeRef::Kind::Any: return v;
        case TypeRef::Kind::Null: return "grav_any_null()";
        case TypeRef::Kind::Int:
            return t.isUnsigned ? "grav_any_uint((unsigned long long)(" + v + "))"
                                : "grav_any_int((long long)(" + v + "))";
        case TypeRef::Kind::Float: return "grav_any_float((double)(" + v + "))";
        case TypeRef::Kind::Bool: return "grav_any_bool(" + v + ")";
        case TypeRef::Kind::String: return "grav_any_str(" + v + ")";
        case TypeRef::Kind::Function:
            return "grav_any_fn(" + v + ", \"" + escapeC(typeRefName(t)) + "\")";
        default: break;
    }
    if (t.isNamed() && reg_->isEnum(t.name))
        return "grav_any_enum((long long)(" + v + "), \"" + t.name + "\", " + enumNameFn(t.name) + "_any)";
    if (t.isNamed() && reg_->isInterface(t.name)) return "grav_any_obj((" + v + ").obj)";
    return "grav_any_obj((void*)(" + v + "))";
}

// `obj as I` checked at run time: a fat pointer with the object's table for I.
std::string CodeGen::ifaceCast(const std::string &obj, const std::string &iface) const {
    return "grav_iface_cast(" + obj + ", &" + mangle(iface) + "__iface, \"" + escapeC(iface) + "\")";
}

std::string CodeGen::unboxAny(const std::string &c, const TypeRef &t) const {
    switch (t.kind) {
        case TypeRef::Kind::Any: return c;
        case TypeRef::Kind::Int:
            return "((" + cTy(t) + ")" + (t.isUnsigned ? "grav_any_to_uint(" : "grav_any_to_int(") + c + "))";
        case TypeRef::Kind::Float: return "((" + cTy(t) + ")grav_any_to_float(" + c + "))";
        case TypeRef::Kind::Bool: return "grav_any_to_bool(" + c + ")";
        case TypeRef::Kind::String: return "grav_any_to_str(" + c + ")";
        case TypeRef::Kind::Function:
            return "grav_any_to_fn(" + c + ", \"" + escapeC(typeRefName(t)) + "\")";
        default: break;
    }
    if (t.isNamed() && reg_->isEnum(t.name))
        return "((" + cTy(t) + ")grav_any_to_enum(" + c + ", \"" + t.name + "\"))";
    if (t.isNamed() && reg_->isInterface(t.name))
        return ifaceCast("grav_any_to_obj(" + c + ", 0)", t.name);
    return "((" + cTy(t) + ")grav_any_to_obj(" + c + ", &" + mangle(t.name) + "_typeinfo))";
}

std::string CodeGen::isAnyTest(const std::string &c, const TypeRef &t) const {
    switch (t.kind) {
        case TypeRef::Kind::Any: return "1";
        case TypeRef::Kind::Int: return "grav_any_is_int(" + c + ")";
        case TypeRef::Kind::Float: return "grav_any_is_float(" + c + ")";
        case TypeRef::Kind::Bool: return "grav_any_is_bool(" + c + ")";
        case TypeRef::Kind::String: return "grav_any_is_str(" + c + ")";
        case TypeRef::Kind::Function:
            return "grav_any_is_fn(" + c + ", \"" + escapeC(typeRefName(t)) + "\")";
        default: break;
    }
    if (t.isNamed() && reg_->isEnum(t.name)) return "grav_any_is_enum(" + c + ", \"" + t.name + "\")";
    if (t.isNamed() && reg_->isInterface(t.name))
        return "(grav_itab_find(grav_any_objptr(" + c + "), &" + mangle(t.name) + "__iface) != 0)";
    return "grav_any_is_obj(" + c + ", &" + mangle(t.name) + "_typeinfo)";
}

std::string CodeGen::emitAs(const Expr &expr, const TypeRef &target) const {
    // Values flowing into an `any` slot are boxed.
    if (target.isAny() && !expr.type.isAny()) return boxAny(expr);
    // A T (or null) flowing into a `T?` slot of a value type is wrapped.
    if (target.isNullable() && !expr.type.isNullable() && target.elem->kind != TypeRef::Kind::String) {
        if (expr.type.kind == TypeRef::Kind::Null) return "((" + cTy(target) + "){ 0 })";
        return "((" + cTy(target) + "){ .has = 1, .v = " + emitAs(expr, *target.elem) + " })";
    }
    std::string e = emitExpr(expr);
    // A null function value.
    if (target.isFunction() && expr.type.kind == TypeRef::Kind::Null)
        return "((GravFn){ 0, 0 })";
    // A null reference flowing into an interface value is an empty fat pointer.
    if (target.isNamed() && reg_->isInterface(target.name) &&
        expr.type.kind == TypeRef::Kind::Null) {
        return "(struct GravIface){ 0, 0 }";
    }
    // Boxing a class instance into an interface value builds a fat pointer
    // (object + the class's table for that interface).
    if (target.isNamed() && reg_->isInterface(target.name) &&
        expr.type.isNamed() && reg_->isClass(expr.type.name)) {
        return "(struct GravIface){ (void*)(" + e + "), &" +
               mangle(expr.type.name) + "__itab__" + mangle(target.name) + " }";
    }
    // Upcasts between named class pointer types need an explicit C cast.
    if (target.isNamed() && reg_->isClass(target.name) && expr.type.isNamed() &&
        reg_->isClass(expr.type.name) && target.name != expr.type.name) {
        return "(" + cTy(target) + ")(" + e + ")";
    }
    return e;
}

std::string CodeGen::copiedSpread(const std::vector<std::string> &before, const Expr &xs, const TypeRef &elem) const {
    std::string v = emitExpr(xs), n, src;
    TypeRef from = elem;
    if (xs.type.isArray()) {
        from = *xs.type.elem;
        n = xs.type.isSlice() ? v + "__n" : std::to_string(xs.type.arrayLen);
        src = xs.type.isSlice() ? v : "(" + v + ").data";
    } else {
        if (const FieldInfo *data = reg_->findField(xs.type.name, "data"); data && data->type.elem) from = *data->type.elem;
        n = "(" + v + ")->len";
        src = "(" + v + ")->data";
    }
    // Room for a few on the stack; more take a block that goes with the statement's temporaries.
    const std::string elemTy = cTy(elem), count = std::to_string(before.size());
    const std::string cap = std::to_string(before.size() + 16);
    std::string room = "(" + elemTy + "[" + cap + "]){ ";
    for (const auto &b : before) room += b + ", ";
    if (before.empty()) room += "0";
    room += " }, " + cap + ", " + count + ", " + src + ", " + n;
    std::string out = (before.empty() ? "" : count + " + ") + n + ", ";
    if (from == elem) return out + "(" + elemTy + "*)grav_spread(" + room + ", sizeof(" + elemTy + "))";
    std::string &fn = spreadFns_[typeRefName(from) + " " + typeRefName(elem)];
    if (fn.empty()) {
        fn = "grav_spread__" + std::to_string(spreadFns_.size());
        NameExpr one;
        one.name = "src[i]";
        one.type = from;
        thunks_[fn] = "static " + elemTy + "* " + fn + "(" + elemTy + "* small, int cap, int before, " + cTy(from) +
                      " const* src, int n) {\n    " + elemTy + "* out = (" + elemTy +
                      "*)grav_spread_room(small, cap, before, n, sizeof(" + elemTy + "));\n" +
                      "    for (int i = 0; i < n; i++) out[before + i] = " + emitAs(one, elem) + ";\n    return out;\n}\n";
    }
    return out + fn + "(" + room + ")";
}

std::string CodeGen::argList(const std::vector<ExprPtr> &args, const std::vector<TypeRef> &params,
                             bool variadic, bool spread, bool borrowed) const {
    auto pass = [&](const Expr &a, const TypeRef &t) { return borrowed ? emitAs(a, t) : emitStable(a, t); };
    std::string out;
    size_t fixed = variadic ? params.size() - 1 : args.size();
    for (size_t i = 0; i < fixed; ++i) {
        if (i) out += ", ";
        out += i < params.size() ? pass(*args[i], params[i]) : emitExpr(*args[i]);
    }
    if (!variadic) return out;
    if (fixed) out += ", ";
    if (spread) { // `...xs`: its length and its elements
        const Expr &xs = *args.back();
        if (xs.copiedSpread) {
            std::vector<std::string> before;
            for (size_t i = fixed; i + 1 < args.size(); ++i) before.push_back(pass(*args[i], params.back()));
            return out + copiedSpread(before, xs, params.back());
        }
        std::string v = emitExpr(xs);
        if (xs.type.isSlice()) return out + v + "__n, " + v;
        if (xs.type.isArray()) return out + std::to_string(xs.type.arrayLen) + ", (" + v + ").data";
        return out + "(" + v + ")->len, (" + v + ")->data";
    }
    const TypeRef &elem = params.back();
    std::string elemTy = cTy(elem);
    size_t count = args.size() - fixed;
    out += std::to_string(count) + ", ";
    if (count == 0) return out + "(" + elemTy + "*)0"; // no variadic args
    out += "(" + elemTy + "[]){ ";
    for (size_t i = fixed; i < args.size(); ++i) {
        if (i > fixed) out += ", ";
        out += pass(*args[i], elem);
    }
    return out + " }";
}

std::string CodeGen::ctorArgs(const std::vector<ExprPtr> &args, const ConstructorDecl *ctor, bool spread) const {
    std::vector<TypeRef> params;
    if (ctor) for (const auto &p : ctor->params) params.push_back(p.type);
    return argList(args, params, ctor && !ctor->params.empty() && ctor->params.back().variadic, spread);
}

const ConstructorDecl *CodeGen::chosenCtor(const NewExpr &e) const {
    const ClassInfo *ci = reg_->cls(e.className);
    return ci && e.ctorIndex >= 0 && e.ctorIndex < static_cast<int>(ci->ctors.size()) ? ci->ctors[e.ctorIndex] : nullptr;
}

std::vector<std::string> CodeGen::cParamTypes(const std::vector<TypeRef> &params, bool variadic) const {
    std::vector<std::string> out;
    for (size_t i = 0; i < params.size(); ++i) {
        bool rest = variadic && i + 1 == params.size();
        if (rest) out.push_back("int");
        out.push_back(cTy(params[i]) + (rest ? "*" : ""));
    }
    return out;
}

// Every reference-typed call / `new` result evaluated here is borrowed: it goes
// on the release list (freed when the statement ends) unless emitOwned() is
// taking it over.
std::string CodeGen::emitExpr(const Expr &expr) const {
    stackCheck("codegen", expr.line, expr.col);
    if (!exprOverride_.empty())
        if (auto it = exprOverride_.find(&expr); it != exprOverride_.end()) return it->second;
    std::string out = emitExprRaw(expr);
    if (isRefProducer(expr)) {
        if (ownedRoot_ == &expr) { ownedRoot_ = nullptr; return out; }
        return autoreleaseOf(expr.type, out);
    }
    return out;
}

std::string CodeGen::emitExprRaw(const Expr &expr) const {
    if (auto *e = as<const IntLiteralExpr>(&expr)) return e->raw;
    if (auto *e = as<const FloatLiteralExpr>(&expr)) return e->raw;
    if (auto *e = as<const BoolLiteralExpr>(&expr))
        return e->value ? "true" : "false";
    if (auto *e = as<const StringLiteralExpr>(&expr))
        return "\"" + escapeC(e->value) + "\"";
    if (as<const NullLiteralExpr>(&expr)) return "0";
    if (auto *e = as<const CBlockExpr>(&expr)) return hoistIncludes(e->code);
    if (auto *e = as<const NameExpr>(&expr)) {
        if (!e->fnRef.empty()) return emitFnRef(*e);
        if (e->unwrapNullable) return "(" + e->name + ").v"; // a narrowed `T?` local
        return e->resolvedGlobal.empty() ? e->name : e->resolvedGlobal;
    }
    if (auto *e = as<const LambdaExpr>(&expr)) return emitLambdaValue(*e);
    if (as<const SelfExpr>(&expr)) return "self";
    if (as<const SuperExpr>(&expr))               // self, viewed as its parent
        return expr.type.isNamed() && reg_->isClass(expr.type.name) ? "((" + cTy(expr.type) + ")self)" : "self";

    if (auto *e = as<const BinaryExpr>(&expr)) {
        // Comparing an interface value against null tests its object pointer.
        if (e->op == BinaryOp::Eq || e->op == BinaryOp::NotEq) {
            if (e->left->type.isNullable() || e->right->type.isNullable()) return nullableEq(*e);
            auto isIface = [&](const Expr &x) {
                return x.type.isNamed() && reg_->isInterface(x.type.name);
            };
            const Expr *iface = nullptr;
            if (isIface(*e->left) && e->right->type.kind == TypeRef::Kind::Null)
                iface = e->left.get();
            else if (isIface(*e->right) && e->left->type.kind == TypeRef::Kind::Null)
                iface = e->right.get();
            if (iface)
                return "((" + emitExpr(*iface) + ").obj " + binaryOpSymbol(e->op) + " 0)";
            // `x == null` on an any tests for an empty box.
            const Expr *anyv = nullptr;
            if (e->left->type.isAny() && e->right->type.kind == TypeRef::Kind::Null) anyv = e->left.get();
            else if (e->right->type.isAny() && e->left->type.kind == TypeRef::Kind::Null) anyv = e->right.get();
            if (anyv)
                return "((" + emitExpr(*anyv) + ").tag " + binaryOpSymbol(e->op) + " GRAV_ANY_NULL)";
            // `any == value`: box the other side and compare the boxed values.
            if ((e->left->type.isAny() || e->right->type.isAny()) && e->overloadMethod.empty())
                return std::string(e->op == BinaryOp::Eq ? "" : "!") + "grav_any_eq(" +
                       boxAny(*e->left) + ", " + boxAny(*e->right) + ")";
            // Function values compare their code pointer against null.
            const Expr *fnv = nullptr;
            if (e->left->type.isFunction() && e->right->type.kind == TypeRef::Kind::Null)
                fnv = e->left.get();
            else if (e->right->type.isFunction() && e->left->type.kind == TypeRef::Kind::Null)
                fnv = e->right.get();
            if (fnv)
                return "((" + emitExpr(*fnv) + ").fn " + binaryOpSymbol(e->op) + " 0)";
        }
        // A class operator method: `a + b` -> a.op_add(b) (receiver evaluated once).
        if (!e->overloadMethod.empty()) {
            std::vector<TypeRef> params;
            if (const MethodInfo *mi = reg_->findMethod(e->overloadClass, e->overloadMethod))
                params = mi->paramTypes;
            const Expr &recv = e->overloadSwap ? *e->right : *e->left;  // `a > b` calls b.op_lt(a)
            const Expr &other = e->overloadSwap ? *e->left : *e->right;
            // Both sides are held for the call unless the operator method can release nothing.
            bool borrowed = releaseFreeOperator(recv.type.isNamed() ? recv.type.name : "", e->overloadClass,
                                                e->overloadMethod);
            std::string arg = params.empty() ? emitExpr(other)
                            : borrowed ? emitAs(other, params[0]) : emitStable(other, params[0]);
            std::string call = methodCall(borrowed ? emitAs(recv, recv.type) : emitStable(recv, recv.type),
                                          recv.type, e->overloadMethod, arg);
            return e->overloadNegate ? "(!" + call + ")" : call;
        }
        // `+` chains on strings fuse into one allocation (see emitStringExpr).
        if (e->stringConcat) return emitStringExpr(*e);
        std::string l = emitExpr(*e->left);
        // The right side of && and || runs only sometimes, so it is ordered on its own.
        bool shortCircuit = e->op == BinaryOp::And || e->op == BinaryOp::Or;
        std::string r = shortCircuit ? emitOrdered(*e->right) : emitExpr(*e->right);
        // String ==/!= compares contents (not pointers).
        if ((e->op == BinaryOp::Eq || e->op == BinaryOp::NotEq) &&
            e->left->type.kind == TypeRef::Kind::String &&
            e->right->type.kind == TypeRef::Kind::String)
        {
            std::string neg = e->op == BinaryOp::Eq ? "" : "!";
            return neg + "grav_streq(" + l + ", " + r + ")";
        }
        // String ordering compares bytes.
        if (isComparison(e->op) && e->left->type.kind == TypeRef::Kind::String &&
            e->right->type.kind == TypeRef::Kind::String) {
            return "(strcmp(" + l + ", " + r + ") " + binaryOpSymbol(e->op) + " 0)";
        }
        // Value equality for kinds C cannot compare with `==`.
        if ((e->op == BinaryOp::Eq || e->op == BinaryOp::NotEq) && e->left->type == e->right->type) {
            const TypeRef &lt = e->left->type;
            bool special = lt.isFunction() || lt.isBinary() || (lt.isArray() && !lt.isSlice()) ||
                           (lt.isNamed() && (reg_->isInterface(lt.name) || reg_->isStruct(lt.name)));
            if (special) {
                if (lt.isArray()) { // needs addressable operands: compare through temps
                    std::string ty = cTy(lt);
                    return std::string(e->op == BinaryOp::Eq ? "" : "!") +
                           "(memcmp((" + ty + "[]){" + l + "}, (" + ty + "[]){" + r + "}, sizeof(" +
                           ty + ")) == 0)";
                }
                return std::string(e->op == BinaryOp::Eq ? "" : "!") + equalExpr(lt, l, r);
            }
        }
        if (e->op == BinaryOp::Pow) {
            if (e->type.kind == TypeRef::Kind::Float)
                return "((" + cTy(e->type) + ")pow((double)(" + l + "), (double)(" + r + ")))";
            return "((" + cTy(e->type) + ")grav_ipow((long long)(" + l + "), (long long)(" + r + ")))";
        }
        if ((e->op == BinaryOp::Div || e->op == BinaryOp::Mod) && e->type.kind == TypeRef::Kind::Int)
            return checkedDivision(e->op, e->type, l, r, *e->right);
        if (e->op == BinaryOp::Mod && e->type.kind == TypeRef::Kind::Float)
            return "((" + cTy(e->type) + ")fmod((double)(" + l + "), (double)(" + r + ")))";
        return "(" + l + " " + binaryOpSymbol(e->op) + " " + r + ")";
    }
    if (auto *e = as<const UnaryExpr>(&expr)) {
        const char *op = e->op == UnaryOp::BitNot ? "~" : "!";
        return std::string("(") + op + emitExpr(*e->operand) + ")";
    }
    if (auto *e = as<const TernaryExpr>(&expr)) {
        // Each branch runs only sometimes, so each is ordered on its own.
        return "(" + emitExpr(*e->cond) + " ? " +
               emitOrdered(*e->thenExpr, [&] { return emitAs(*e->thenExpr, e->type); }) + " : " +
               emitOrdered(*e->elseExpr, [&] { return emitAs(*e->elseExpr, e->type); }) + ")";
    }
    if (auto *e = as<const AsExpr>(&expr)) {
        // Into / out of `any`: box, or a checked unbox (panics on the wrong type).
        if (e->target.isAny()) return boxAny(*e->operand);
        if (e->operand->type.isAny()) return unboxAny(emitExpr(*e->operand), e->target);
        // Pointer casts spell out the C pointer type explicitly.
        if (e->target.isPointer())
            return "((" + cTy(e->target) + ")(" + emitExpr(*e->operand) + "))";
        // Named targets reuse the upcast/box logic; primitives do a C cast.
        // A number into an enum must name one of its members.
        if (e->target.isNamed() && reg_->isEnum(e->target.name)) {
            if (e->operand->type == e->target) return emitExpr(*e->operand);
            const EnumInfo *ei = reg_->en(e->target.name);
            if (ei && ei->decl && ei->decl->customValues)
                return "((" + cTy(e->target) + ")" + structName(e->target.name) + "__check((long long)(" +
                       emitExpr(*e->operand) + ")))";
            return "((" + cTy(e->target) + ")grav_enum_check((long long)(" + emitExpr(*e->operand) + "), " +
                   std::to_string(ei ? ei->members.size() : 0) + ", \"" + escapeC(e->target.name) + "\"))";
        }
        const TypeRef &from = e->operand->type;
        // Into an interface the static types do not prove: look up the object's table.
        bool fromIface = from.isNamed() && reg_->isInterface(from.name);
        if (e->target.isNamed() && reg_->isInterface(e->target.name) && from != e->target &&
            !(from.isNamed() && reg_->isClass(from.name) && reg_->classImplements(from.name, e->target.name)) &&
            (fromIface || (from.isNamed() && reg_->isClass(from.name))))
            return ifaceCast(fromIface ? "(" + emitExpr(*e->operand) + ").obj" : "(void*)(" + emitExpr(*e->operand) + ")",
                             e->target.name);
        // From an interface to a class: the object inside must be one.
        if (fromIface && e->target.isNamed() && reg_->isClass(e->target.name))
            return "((" + cTy(e->target) + ")grav_cast_check((" + emitExpr(*e->operand) + ").obj, &" +
                   mangle(e->target.name) + "_typeinfo))";
        // A downcast checks the object's class.
        if (e->target.isNamed() && from.isNamed() && from != e->target && reg_->isClass(from.name) &&
            reg_->isClass(e->target.name) && reg_->isSubclass(e->target.name, from.name))
            return "((" + cTy(e->target) + ")grav_cast_check((void*)(" + emitExpr(*e->operand) + "), &" +
                   mangle(e->target.name) + "_typeinfo))";
        if (e->target.isNamed()) return emitAs(*e->operand, e->target);
        std::string inner = emitExpr(*e->operand);
        return emitPrimCast(e->target, *e->operand, inner);
    }
    if (auto *e = as<const IsExpr>(&expr)) {
        if (e->operand->type.isAny()) return isAnyTest(emitExpr(*e->operand), e->target);
        const TypeRef &from = e->operand->type;
        std::string obj = emitExpr(*e->operand);
        if (from.isNamed() && reg_->isInterface(from.name)) obj = "(" + obj + ").obj";
        if (reg_->isInterface(e->className))
            return "(grav_itab_find(" + obj + ", &" + mangle(e->className) + "__iface) != 0)";
        return "grav_is_instance(" + obj + ", &" + mangle(e->className) + "_typeinfo)";
    }
    if (auto *e = as<const AwaitExpr>(&expr)) {
        // `await f`: wait for the task (re-throwing its exception) and read the result.
        if (e->type.isVoid()) return "((void)grav_await(" + emitExpr(*e->operand) + "))";
        return "(*(" + cTy(e->type) + "*)grav_await(" + emitExpr(*e->operand) + "))";
    }
    if (auto *e = as<const AddrOfExpr>(&expr)) {
        return "(&" + emitExpr(*e->operand) + ")";
    }
    if (auto *e = as<const DerefExpr>(&expr)) {
        return "(*" + emitExpr(*e->operand) + ")";
    }
    if (auto *e = as<const CoalesceExpr>(&expr)) {
        // `a ?? b` -> "is a null? then b else a", evaluating `a` once and `b`
        // (in its own left-to-right order) only when needed.
        std::string l = emitExpr(*e->left);
        std::string r = emitOrdered(*e->right, [&] { return emitAs(*e->right, e->type); });
        const TypeRef &lt = e->left->type;
        if (lt.isNullable()) {
            bool str = lt.elem->kind == TypeRef::Kind::String;
            std::string val = str || e->type.isNullable() ? "grav_co_" : "grav_co_.v";
            return "({ " + cTy(lt) + " grav_co_ = " + l + "; " + (str ? "grav_co_ != 0" : "grav_co_.has") + " ? " +
                   val + " : " + r + "; })";
        }
        bool iface = lt.isNamed() && reg_->isInterface(lt.name);
        std::string guard = iface ? "grav_co_.obj != 0" : "grav_co_ != 0";
        if (lt == e->type)
            return "({ " + cTy(lt) + " grav_co_ = " + l + "; " + guard + " ? grav_co_ : " + r + "; })";
        // A different result type: convert the bound value, not `a` again.
        auto prev = exprOverride_.find(e->left.get());
        std::string saved = prev != exprOverride_.end() ? prev->second : "";
        exprOverride_[e->left.get()] = "grav_co_";
        std::string conv = emitAs(*e->left, e->type);
        if (saved.empty()) exprOverride_.erase(e->left.get());
        else exprOverride_[e->left.get()] = saved;
        return "({ " + cTy(lt) + " grav_co_ = " + l + "; " + guard + " ? " + conv + " : " + r + "; })";
    }
    if (auto *e = as<const IncDecExpr>(&expr)) {
        std::string op = e->isIncrement ? "++" : "--";
        std::string t = emitExpr(*e->target);
        return e->isPrefix ? ("(" + op + t + ")") : ("(" + t + op + ")");
    }
    if (auto *e = as<const CastExpr>(&expr)) {
        std::string inner = emitExpr(*e->operand);
        return emitPrimCast(e->target, *e->operand, inner);
    }
    if (auto *e = as<const SizeofExpr>(&expr)) {
        if (e->isType) return "sizeof(" + sizeofSpelling(e->target) + ")";
        return "sizeof(" + emitExpr(*e->operand) + ")";
    }
    if (auto *e = as<const ArrayLiteralExpr>(&expr)) {
        if (e->built) { // a collection literal: the code that builds it, owned by this expression's user
            const Expr *saved = ownedRoot_;
            ownedRoot_ = e->built.get();
            std::string out = emitExpr(*e->built);
            ownedRoot_ = saved;
            return out;
        }
        // `[a, b, c]` -> a compound literal of the backing array struct.
        std::string out = "(" + cTy(e->type) + "){ { ";
        const TypeRef elem = e->type.elem ? *e->type.elem : TypeRef::prim(TypeRef::Kind::Int);
        for (size_t i = 0; i < e->elements.size(); ++i) {
            if (i) out += ", ";
            out += emitOwned(*e->elements[i], elem); // the literal owns its elements
        }
        return out + " } }";
    }
    if (auto *e = as<const IndexExpr>(&expr)) {
        // `obj[k]` on a class with `operator[]` -> obj.op_index(k).
        if (!e->overloadClass.empty()) {
            std::vector<TypeRef> params;
            if (const MethodInfo *mi = reg_->findMethod(e->overloadClass, e->overloadMethod))
                params = mi->paramTypes;
            std::vector<const Expr *> keys{e->index.get()};
            for (const auto &m : e->more) keys.push_back(m.get());
            // The receiver and keys are held for the call unless operator[] can release nothing.
            bool borrowed = releaseFreeOperator(e->base->type.isNamed() ? e->base->type.name : "",
                                                e->overloadClass, e->overloadMethod);
            std::string args;
            for (size_t i = 0; i < keys.size(); ++i)
                args += (i ? ", " : "") + (i < params.size() ? (borrowed ? emitAs(*keys[i], params[i])
                                                                         : emitStable(*keys[i], params[i]))
                                                             : emitExpr(*keys[i]));
            return methodCall(borrowed ? emitAs(*e->base, e->base->type) : emitStable(*e->base, e->base->type),
                              e->base->type, e->overloadMethod, args);
        }
        if (e->isSlice) return emitSlice(*e);
        std::string base = emitExpr(*e->base);
        std::string idx = emitExpr(*e->index);
        // Fixed arrays index through their `.data` member; slices and pointers
        // index directly.
        if (e->base->type.isArray() && !e->base->type.isSlice())
            return "(" + base + ").data[" + checkedIndex(idx, e->base->type.arrayLen) + "]";
        if (e->base->type.kind == TypeRef::Kind::String) return "grav_str_byte(" + base + ", " + idx + ")";
        // `b[i]` on a binary value: its byte, checked against its length (the value read once).
        if (e->base->type.isBinary())
            return "({ GravBytes grav_bb = " + base + "; grav_bb.data[grav_idx(" + idx + ", grav_bb.len)]; })";
        // A slice (a variadic parameter) carries its length alongside.
        if (e->base->type.isSlice() && as<const NameExpr>(e->base.get()))
            return "(" + base + ")[grav_idx(" + idx + ", " + base + "__n)]";
        return "(" + base + ")[" + idx + "]";
    }
    if (auto *e = as<const NewExpr>(&expr)) {
        std::string out = ctorCName(e->className, e->ctorIndex) + "(" + ctorArgs(e->args, chosenCtor(*e), e->spreadLast) + ")";
        // A data enum variant is typed as its enum: `Shape.Circle(1.0)` is a Shape.
        if (e->type.isNamed() && e->type.name != e->className)
            out = "((" + cType(e->type) + ")" + out + ")";
        return out;
    }
    if (auto *e = as<const StructLiteralExpr>(&expr)) {
        std::string out = "(" + structName(e->typeName) + "){ ";
        if (e->fields.empty()) return out + "0 }"; // initializes the __empty member
        for (size_t i = 0; i < e->fields.size(); ++i) {
            if (i) out += ", ";
            const FieldInfo *f = reg_->findStructField(e->typeName, e->fields[i].name);
            // The literal owns its reference fields (K__release gives them back).
            std::string v = f ? emitOwned(*e->fields[i].value, f->type)
                              : emitExpr(*e->fields[i].value);
            out += "." + memberCName(e->fields[i].name) + " = " + v;
        }
        return out + " }";
    }
    if (auto *e = as<const CallExpr>(&expr)) return emitCall(*e);
    if (auto *e = as<const MemberExpr>(&expr)) {
        // `EnumType.Member` lowers to the C enum constant.
        if (e->kind == MemberKind::EnumValue)
            return enumConst(e->qualified, e->member);
        if (e->bound) { // a method used as a value: its lambda, which this expression's user owns
            const Expr *saved = ownedRoot_;
            ownedRoot_ = e->bound.get();
            std::string out = emitExpr(*e->bound);
            ownedRoot_ = saved;
            return out;
        }
        // `Class.staticField` lowers to the static global's C name.
        if (e->kind == MemberKind::StaticField)
            return e->qualified;
        // `slice.length` is the runtime count passed alongside the pointer.
        if (e->object->type.isSlice() && e->member == "length")
            return emitExpr(*e->object) + "__n";
        // `arr.length` is the array's fixed length, a compile-time constant.
        if (e->object->type.isArray() && e->member == "length")
            return std::to_string(e->object->type.arrayLen);
        if (e->object->type.kind == TypeRef::Kind::String && e->member == "length")
            return "((int)grav_str_len(" + emitExpr(*e->object) + "))";
        // `bytes.length` is the runtime byte count stored alongside the buffer.
        if (e->object->type.isBinary() && e->member == "length")
            return "(int)((" + emitExpr(*e->object) + ").len)";
        // Field read: structs are values (`.`), class instances are pointers (`->`).
        bool valueObj = e->object->type.isNamed() && reg_->isStruct(e->object->type.name);
        std::string obj = emitExpr(*e->object);
        std::string access = "(" + obj + (valueObj ? ")." : ")->") + memberCName(e->member);
        // A weak field reads as the object (held until the statement ends) or null.
        if (!valueObj && isWeakField(*e))
            access = "((" + cTy(e->type) + ")grav_weak_load((void*)" + access + "))";
        // `a?.field` guards against a null object, yielding a zero value when null.
        if (e->optional) {
            std::string nul = e->type.kind == TypeRef::Kind::String ? "\"\"" : "0";
            return "(" + obj + " != 0 ? " + access + " : " + nul + ")";
        }
        return access;
    }
    return "/*?*/ 0";
}

std::string CodeGen::hoistIncludes(const std::string &code) const {
    std::string kept;
    size_t i = 0, n = code.size();
    while (i < n) {
        size_t eol = code.find('\n', i);
        if (eol == std::string::npos) eol = n;
        std::string ln = code.substr(i, eol - i);
        size_t s = 0;
        while (s < ln.size() && (ln[s] == ' ' || ln[s] == '\t')) s++;
        bool directive = ln.compare(s, 8, "#include") == 0 || ln.compare(s, 7, "#pragma") == 0;
        if (directive) {
            hoisted_ += ln.substr(s) + "\n";
        } else {
            kept += ln;
            if (eol < n) kept += "\n";
        }
        i = (eol < n) ? eol + 1 : n;
    }
    return kept;
}

std::string CodeGen::emitCall(const CallExpr &call) const {
    switch (call.kind) {
        case CallKind::Builtin: {
            if (call.targetName == "reflect") // a fresh ClassInfo, on the release list
                return "((" + cTy(call.type) + ")grav_autorelease((void*)" + methodCName("std.core.ClassInfo", "__fromType") +
                       "((unsigned char*)&" + mangle(call.ownerClass) + "_typeinfo)))";
            if (call.targetName == "nameof") return "\"" + escapeC(call.ownerClass) + "\"";
            if (call.targetName == "__restSize" || call.targetName == "__restEmpty") { // a variadic parameter's
                std::string n = emitExpr(*static_cast<const MemberExpr *>(call.callee.get())->object) + "__n";
                return call.targetName == "__restSize" ? n : "(" + n + " == 0)";
            }
            if (call.targetName == "typename") {
                if (call.args[0]->type.isAny()) return "grav_any_typename(" + emitExpr(*call.args[0]) + ")";
                return "grav_typename(" + emitExpr(*call.args[0]) + ")";
            }
            if (call.targetName == "isInstance") {
                return "grav_is_instance(" + emitExpr(*call.args[0]) + ", &" +
                       mangle(call.ownerClass) + "_typeinfo)";
            }
            if (call.targetName == "free") {
                // Class instances run their destructor chain before release.
                const TypeRef &ft = call.args[0]->type;
                if (ft.isNamed() && reg_->isClass(ft.name))
                    return "grav_free_user((void*)(" + emitExpr(*call.args[0]) + "))";
                if (ft.isFuture()) // waits for the task (its record goes with its last future)
                    return "grav_task_wait(" + emitExpr(*call.args[0]) + ")";
                if (ft.isFunction() || ft.kind == TypeRef::Kind::String) // counted: released with their last reference
                    return "((void)(" + emitExpr(*call.args[0]) + "))";
                return "free((void*)(" + emitExpr(*call.args[0]) + "))";
            }
            if (call.targetName == "exit") return "exit(" + emitExpr(*call.args[0]) + ")";
            if (call.targetName == "panic")
                return "grav_panic(" + emitExpr(*call.args[0]) + ")";
            if (call.targetName == "assert") {
                std::string cond = emitExpr(*call.args[0]);
                SourceMapEntry o = origin(call.line);
                std::string loc = "\"" + escapeC(o.file) + ":" + std::to_string(o.line) + "\"";
                std::string msg = call.args.size() == 2 ? emitExpr(*call.args[1]) : ("\"" + escapeC(cond) + "\"");
                return "grav_assert_at(" + cond + ", " + msg + ", " + loc + ")";
            }
            if (call.targetName == "__retain") return retainOf(call.args[0]->type, emitExpr(*call.args[0]));
            if (call.targetName == "__memOf") {
                const TypeRef &t = call.args[0]->type;
                if (refKind(t) == RefKind::Str) return "grav_mem_str(" + emitExpr(*call.args[0]) + ")";
                if (refKind(t) == RefKind::Any) return "grav_mem_any(" + emitExpr(*call.args[0]) + ")";
                return "((long long)0)";
            }
            if (call.targetName == "__visit") { // report a buffer element to the cycle collector
                std::string v = visitOf(call.args[0]->type, emitExpr(*call.args[0]));
                return v.empty() ? "((void)0)" : "(" + v.substr(0, v.size() - 1) + ")";
            }
            if (call.targetName == "__release") {
                std::string r = releaseOf(call.args[0]->type, emitExpr(*call.args[0]));
                if (r.empty()) return "((void)0)";
                return "(" + r.substr(0, r.size() - 1) + ")"; // as an expression
            }
            if (call.targetName == "__show") {
                const TypeRef &t = call.args[0]->type;
                bool boxable = !(t.isNamed() && reg_->isStruct(t.name)) && !t.isArray() &&
                               !t.isBinary() && !t.isPointer();
                if (boxable) return "grav_any_to_string(" + boxAny(*call.args[0]) + ")";
                return displayC(emitExpr(*call.args[0]), t, false);
            }
            if (call.targetName == "__unwrap") return unwrapC(*call.args[0]);
            if (call.targetName == "__cast") return emitExpr(*call.args[0]);   // long(x), byte(x), ...
            if (call.targetName == "__repr") return displayC(emitExpr(*call.args[0]), call.args[0]->type, true);
            if (call.targetName == "__fmt") {
                auto *spec = static_cast<const StringLiteralExpr *>(call.args[1].get());
                return formatC(emitExpr(*call.args[0]), call.args[0]->type, spec->value);
            }
            if (call.targetName == "assertEq") {
                SourceMapEntry o = origin(call.line);
                std::string loc = "\"" + escapeC(o.file) + ":" + std::to_string(o.line) + "\"";
                std::string msg = call.args.size() == 3 ? emitExpr(*call.args[2]) : "\"\"";
                const TypeRef &at = call.args[0]->type;
                const TypeRef &bt = call.args[1]->type;
                bool boxable = !(at.isNamed() && reg_->isStruct(at.name)) && !at.isArray() &&
                               !at.isBinary() && !at.isPointer() &&
                               !(bt.isNamed() && reg_->isStruct(bt.name)) && !bt.isArray() &&
                               !bt.isBinary() && !bt.isPointer();
                if (boxable)
                    return "grav_assert_eq(" + boxAny(*call.args[0]) + ", " + boxAny(*call.args[1]) +
                           ", " + msg + ", " + loc + ")";
                return "grav_assert_at(" + equalExpr(at, emitExpr(*call.args[0]), emitExpr(*call.args[1])) +
                       ", \"assertEq: the values differ\", " + loc + ")";
            }
            if (call.targetName == "cwd") return "grav_cwd()";
            if (call.targetName == "env") return "grav_env(" + emitExpr(*call.args[0]) + ")";
            if (call.targetName == "input") return "grav_input()";
            if (call.targetName == "argc") return "grav_argc";
            if (call.targetName == "argv")
                return "grav_argv_at(" + emitExpr(*call.args[0]) + ")";
            if (call.targetName == "str") return emitToString(*call.args[0]);
            // print
            if (call.args.empty()) return "puts(\"\")";
            return emitPrint(*call.args[0]);
        }
        case CallKind::FreeFunction: {
            const auto &set = reg_->funcOverloads(call.targetName);
            const FunctionInfo *fi = reg_->func(call.targetName);
            // Use the exact overload chosen during type checking.
            for (const auto &cand : set)
                if (cand.overloadIndex == call.resolvedOverload) { fi = &cand; break; }
            std::vector<TypeRef> params = fi ? fi->paramTypes : std::vector<TypeRef>{};
            // An async function call queues a task and yields its future.
            std::string out = funcCName(call.targetName, call.resolvedOverload) +
                              (fi && fi->isAsync ? "__spawn(" : "(");
            return out + argList(call.args, params, fi && fi->isVariadic, call.spreadLast) + ")";
        }
        case CallKind::StaticMethod: {
            std::vector<TypeRef> params;
            const MethodInfo *mi = reg_->findMethod(call.targetName, call.methodName);
            if (mi) params = mi->paramTypes;
            // `Sub.m()` for a static method inherited from a base: the base's function.
            std::string out = methodCName(mi ? mi->definingClass : call.targetName, call.methodName) + "(";
            // (fields need no holding for a method that can release nothing)
            return out + argList(call.args, params, mi && mi->isVariadic, call.spreadLast, releaseFreeCall(call)) + ")";
        }
        case CallKind::InstanceMethod: {
            auto *mem = as<const MemberExpr>(call.callee.get());
            TypeRef recv = mem->object->type;
            if (!(recv.isNamed() && (reg_->isClass(recv.name) || reg_->isInterface(recv.name))))
                recv = TypeRef::named(call.ownerClass);
            std::vector<TypeRef> params;
            const MethodInfo *mi = call.ifaceDispatch
                                       ? reg_->findInterfaceMethod(call.ownerClass, call.methodName)
                                       : reg_->findMethod(call.ownerClass, call.methodName);
            if (mi) params = mi->paramTypes;
            // The receiver and arguments are held for the call (a method may drop
            // its own owner), unless the method can release nothing.
            bool borrowed = releaseFreeCall(call);
            const bool variadic = mi && mi->isVariadic;
            std::string args = argList(call.args, params, variadic, call.spreadLast, borrowed);
            std::string obj = mem->optional ? emitExpr(*mem->object)
                            : borrowed ? emitAs(*mem->object, mem->object->type) : emitStable(*mem->object, mem->object->type);
            // `-> Self`: the C function returns its own class; the call is typed as the receiver's.
            auto asSelf = [&](const std::string &c) {
                return mi && mi->returnsSelf && !call.ifaceDispatch ? "((" + cTy(call.type) + ")(" + c + "))" : c;
            };
            if (!mem->optional) return asSelf(methodCall(obj, recv, call.methodName, args));
            // `a?.m(...)`: a side-effect-free receiver keeps the cheap inline guard
            // (and skips evaluating the arguments); anything else goes through a
            // null-checking thunk so the receiver is evaluated once.
            bool simple = as<const NameExpr>(mem->object.get()) ||
                          as<const SelfExpr>(mem->object.get());
            // Receiver and arguments in left-to-right order (the arguments of the
            // inline form run only for a non-null receiver).
            std::vector<const Expr *> ops, hs;
            if (!simple) ops.push_back(mem->object.get());
            for (const auto &a : call.args) ops.push_back(a.get());
            orderOperands(ops, hs, /*hoistLast=*/true, call.spreadLast);
            auto render = [&](bool nullSafe) {
                return withHoists(hs, [&] {
                    std::string o = nullSafe ? emitExpr(*mem->object) : obj;
                    return methodCall(o, recv, call.methodName, argList(call.args, params, variadic, call.spreadLast), nullSafe);
                });
            };
            if (!simple) return asSelf(render(/*nullSafe=*/true));
            bool iface = reg_->isInterface(recv.name);
            std::string guard = iface ? "(" + obj + ").obj != 0" : obj + " != 0";
            std::string out = asSelf(render(/*nullSafe=*/false));
            if (call.type.isVoid()) return "(" + guard + " ? (" + out + ", 0) : 0)";
            std::string nul = call.type.kind == TypeRef::Kind::String ? "\"\"" : "0";
            return "(" + guard + " ? " + out + " : " + nul + ")";
        }
        case CallKind::FnValue: return emitFnCall(call);
        case CallKind::SuperConstructor: {
            const ClassInfo *pc = reg_->cls(call.ownerClass);
            if (!pc || call.resolvedOverload >= static_cast<int>(pc->ctors.size()))
                return "((void)0)"; // parent has no ctor body
            std::string args = ctorArgs(call.args, pc->ctors[call.resolvedOverload], call.spreadLast);
            return ctorInitCName(call.ownerClass, call.resolvedOverload) + "((" + structName(call.ownerClass) + "*)self" +
                   (args.empty() ? "" : ", ") + args + ")";
        }
        case CallKind::SuperMethod: {
            std::vector<TypeRef> params;
            const MethodInfo *mi = reg_->findMethod(call.ownerClass, call.methodName);
            if (mi) params = mi->paramTypes;
            std::string args = argList(call.args, params, mi && mi->isVariadic, call.spreadLast);
            std::string out = methodCName(call.ownerClass, call.methodName) + "((" + structName(call.ownerClass) + "*)self" +
                              (args.empty() ? "" : ", ") + args;
            if (mi && mi->returnsSelf) return "((" + cTy(call.type) + ")(" + out + ")))";   // typed as this class
            return out + ")";
        }
        default:
            return "/*unresolved call*/ 0";
    }
}

} // namespace grav
