#include "common/stack_guard.h"
#include "sema/typechecker.h"
#include "sema/monomorph.h"

#include <algorithm>
#include <functional>
#include <unordered_set>

namespace grav {

namespace {
std::string joinDots(const std::vector<std::string> &parts, size_t count) {
    std::string out;
    for (size_t i = 0; i < count; ++i) {
        if (i) out += '.';
        out += parts[i];
    }
    return out;
}
} // namespace

std::optional<std::vector<std::string>>
TypeChecker::flattenNames(const Expr *e) const {
    std::vector<std::string> out;
    const Expr *cur = e;
    while (true) {
        if (auto *m = as<const MemberExpr>(cur)) {
            out.push_back(m->member);
            cur = m->object.get();
        } else if (auto *n = as<const NameExpr>(cur)) {
            out.push_back(n->name);
            break;
        } else {
            return std::nullopt;
        }
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void TypeChecker::checkArgs(const std::vector<ExprPtr> &args,
                            const std::vector<TypeRef> &params, int line, int col,
                            const std::string &what) {
    std::vector<TypeRef> argTypes;
    for (size_t i = 0; i < args.size(); ++i)
        argTypes.push_back(i < params.size() ? checkExprExpect(*args[i], params[i])
                                             : checkExpr(*args[i]));
    if (argTypes.size() != params.size()) {
        error(line, col, what + " expects " + std::to_string(params.size()) +
                             " argument(s), but got " + std::to_string(argTypes.size()));
    }
    size_t n = std::min(argTypes.size(), params.size());
    for (size_t i = 0; i < n; ++i) {
        if (!isAssignable(argTypes[i], params[i])) {
            error(args[i]->line, args[i]->col,
                  "argument " + std::to_string(i + 1) + " to " + what +
                      " expects " + typeRefName(params[i]) + ", but got " +
                      typeRefName(argTypes[i]) + nullHint(argTypes[i], params[i]));
        }
    }
}

void TypeChecker::checkVariadicArgs(const std::vector<ExprPtr> &args,
                                    const std::vector<TypeRef> &params, int line, int col,
                                    const std::string &what) {
    size_t fixed = params.empty() ? 0 : params.size() - 1;
    TypeRef elem = params.empty() ? TypeRef::prim(TypeRef::Kind::Error) : params.back();
    if (args.size() < fixed) {
        error(line, col, what + " expects at least " + std::to_string(fixed) +
                             " argument(s), but got " + std::to_string(args.size()));
    }
    for (size_t i = 0; i < args.size(); ++i) {
        const TypeRef &want = i < fixed ? params[i] : elem;
        TypeRef at = checkExprExpect(*args[i], want);
        if (!isAssignable(at, want))
            error(args[i]->line, args[i]->col,
                  "argument " + std::to_string(i + 1) + " to " + what + " expects " +
                      typeRefName(want) + ", but got " + typeRefName(at) + nullHint(at, want));
    }
}

TypeRef TypeChecker::checkExpr(Expr &expr) {
    stackCheck("type", expr.line, expr.col);
    TypeRef t = TypeRef::prim(TypeRef::Kind::Error);
    // An integer literal is an int, or a long when it needs 64 bits.
    if (auto *lit = as<IntLiteralExpr>(&expr))
        t = lit->value > 2147483647LL || lit->value < -2147483648LL ? TypeRef::integer(64, false)
                                                                   : TypeRef::prim(TypeRef::Kind::Int);
    else if (as<FloatLiteralExpr>(&expr)) t = TypeRef::prim(TypeRef::Kind::Float);
    else if (as<BoolLiteralExpr>(&expr)) t = TypeRef::prim(TypeRef::Kind::Bool);
    else if (as<StringLiteralExpr>(&expr)) t = TypeRef::prim(TypeRef::Kind::String);
    else if (as<NullLiteralExpr>(&expr)) t = TypeRef::prim(TypeRef::Kind::Null);
    else if (as<CBlockExpr>(&expr)) {
        // Inline C may reference any in-scope local by name; mark them all used so
        // we don't warn about "unused" variables consumed only by the C escape.
        for (auto &scope : scopes_)
            for (auto &[n, v] : scope) v.used = true;
        t = TypeRef::prim(TypeRef::Kind::Void); // typed by context
    }
    else if (auto *e = as<SelfExpr>(&expr)) {
        if (currentClass_.empty() || inStatic_) {
            error(e->line, e->col, "'self' is only valid inside an instance method or constructor");
            t = TypeRef::prim(TypeRef::Kind::Error);
        } else {
            t = TypeRef::named(currentClass_);
            captureSelf();
        }
    } else if (auto *e = as<SuperExpr>(&expr)) {
        const ClassInfo *ci = currentClass_.empty() ? nullptr : reg_->cls(currentClass_);
        if (currentClass_.empty() || inStatic_ || !ci || ci->baseClass.empty()) {
            error(e->line, e->col,
                  "'super' is only valid inside an instance method or constructor of a "
                  "class that extends a parent");
            t = TypeRef::prim(TypeRef::Kind::Error);
        } else {
            t = TypeRef::named(ci->baseClass);
            captureSelf();                                 // (`super` is self, seen as its parent)
        }
    } else if (auto *e = as<NameExpr>(&expr)) {
        size_t scopeIdx = 0;
        LocalVar *local = lookupLocalAt(e->name, scopeIdx);
        if (local) {
            local->used = true;
            t = local->type;
            // A narrowed `T?` reads its value; a closure copies the whole `T?`.
            e->unwrapNullable = local->narrowed && local->narrowedFrom.elem->kind != TypeRef::Kind::String;
            if (!lambdaStack_.empty() && noteCapture(e->name, local->narrowed ? local->narrowedFrom : t, scopeIdx) &&
                t.isSlice()) {
                // (also a `yield` body, a match value and a [...] literal: each runs as a lambda)
                error(e->line, e->col, "the variadic parameter '" + e->name + "' cannot be used in a closure (a lambda, a "
                                       "generator, a match value or a collection literal): its elements last only as "
                                       "long as the call; copy what is needed into a variable first");
                t = TypeRef::prim(TypeRef::Kind::Error);
            }
        } else if (std::string gfq = reg_->resolveGlobal(e->name, currentNs_); !gfq.empty()) {
            const GlobalInfo *gi = reg_->global(gfq);
            e->resolvedGlobal = gi->cName;
            t = gi->type;
        } else if (auto fr = tryFunctionRef(*e)) {
            t = *fr; // a named function used as a value
        } else {
            bool generic = false; // `setOf<User>(...)`, read as two comparisons
            if (program_)
                for (const auto &cand : nameCandidates(e->name, currentNs_, program_->uses))
                    generic = generic || program_->generics.functions.count(cand);
            if (generic)
                error(e->line, e->col, "'" + e->name + "' is a generic function: call it, with its type arguments after "
                                       "'::' if it needs them, as in " + e->name + "::<int>(...)");
            else error(e->line, e->col, "use of undeclared variable '" + e->name + "'" +
                                   (currentFunction_.find("__local") != std::string::npos
                                        ? " (a generic local function sees only the block's variables declared before it)"
                                        : ""));
            t = TypeRef::prim(TypeRef::Kind::Error);
        }
    } else if (auto *e = as<BinaryExpr>(&expr)) {
        t = checkBinary(*e);
    } else if (auto *e = as<UnaryExpr>(&expr)) {
        t = checkUnary(*e);
    } else if (auto *e = as<TernaryExpr>(&expr)) {
        t = checkTernary(*e);
    } else if (auto *e = as<AsExpr>(&expr)) {
        t = checkAs(*e);
    } else if (auto *e = as<IsExpr>(&expr)) {
        t = checkIs(*e);
    } else if (auto *e = as<AwaitExpr>(&expr)) {
        t = checkAwait(*e);
    } else if (auto *e = as<AddrOfExpr>(&expr)) {
        t = checkAddrOf(*e);
    } else if (auto *e = as<DerefExpr>(&expr)) {
        t = checkDeref(*e);
    } else if (auto *e = as<CoalesceExpr>(&expr)) {
        t = checkCoalesce(*e);
    } else if (auto *e = as<IncDecExpr>(&expr)) {
        t = checkIncDec(*e);
    } else if (auto *e = as<CastExpr>(&expr)) {
        t = checkCast(*e);
    } else if (auto *e = as<SizeofExpr>(&expr)) {
        t = checkSizeof(*e);
    } else if (auto *e = as<ArrayLiteralExpr>(&expr)) {
        t = checkArrayLiteral(*e);
    } else if (auto *e = as<IndexExpr>(&expr)) {
        t = checkIndex(*e);
    } else if (auto *e = as<NewExpr>(&expr)) {
        t = checkNew(*e);
        unwrapDefaults(e->args);
    } else if (auto *e = as<StructLiteralExpr>(&expr)) {
        t = checkStructLiteral(*e);
    } else if (auto *e = as<CallExpr>(&expr)) {
        t = checkCall(*e);
        if (e->spreadLast && e->kind == CallKind::Builtin && !e->targetName.empty())
            error(e->line, e->col, "'...' spreads into a variadic parameter, and this call has none");
        unwrapDefaults(e->args);
    } else if (auto *e = as<MemberExpr>(&expr)) {
        t = checkMember(*e);
    } else if (auto *e = as<LambdaExpr>(&expr)) {
        t = checkLambda(*e);
    } else if (auto *e = as<DefaultArgExpr>(&expr)) {
        t = checkDefaultArg(*e);
    } else if (auto *e = as<NamedArgExpr>(&expr)) {
        error(e->line, e->col, "named arguments ('" + e->name + ": ...') are for calls to functions, "
                               "methods and constructors by name");
        checkExpr(*e->value);
    }
    expr.type = t;
    return t;
}

TypeRef TypeChecker::checkBinary(BinaryExpr &e) {
    TypeRef lt = checkExpr(*e.left);
    // `x != null && x > 0`: the right side sees x as a value (and `x == null || ...`).
    std::vector<std::string> facts;
    if (e.op == BinaryOp::And || e.op == BinaryOp::Or) nullFacts(*e.left, e.op == BinaryOp::And, facts);
    std::erase_if(facts, [&](const std::string &n) { return exprAssignsName(*e.right, n); });
    pushNarrowing(facts);
    TypeRef rt = checkExpr(*e.right);
    popNarrowing();
    if (lt.isError() || rt.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    // A class operator method (`fn operator+(o: T)`) takes over the operator.
    if (auto ov = tryOperatorOverload(e, lt, rt)) return *ov;

    const char *sym = binaryOpSymbol(e.op);
    if (isLogical(e.op)) {
        if (lt.kind != TypeRef::Kind::Bool || rt.kind != TypeRef::Kind::Bool)
            error(e.line, e.col, std::string("operator '") + sym +
                                     "' requires bool operands, but got " +
                                     typeRefName(lt) + " and " + typeRefName(rt));
        return TypeRef::prim(TypeRef::Kind::Bool);
    }
    // Reference equality against `null`: `obj == null`, `null != obj`, `null == null`.
    if ((e.op == BinaryOp::Eq || e.op == BinaryOp::NotEq) &&
        (lt.kind == TypeRef::Kind::Null || rt.kind == TypeRef::Kind::Null)) {
        auto refOrNull = [&](const TypeRef &x) {
            return x.kind == TypeRef::Kind::Null || x.isPointer() || x.isFunction() || x.isAny() || x.isNullable() ||
                   (x.isNamed() && (reg_->isClass(x.name) || reg_->isInterface(x.name)));
        };
        if (refOrNull(lt) && refOrNull(rt))
            return TypeRef::prim(TypeRef::Kind::Bool);
        const TypeRef &value = refOrNull(lt) ? rt : lt;
        error(e.line, e.col,
              aTypeName(value) + " is never null: only objects, interfaces, functions, "
              "pointers, any values and nullable (T?) values can be compared with null");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    // A `T?` compares (==, !=) with a T or another T?; it has no order or arithmetic.
    if (lt.isNullable() || rt.isNullable()) {
        const TypeRef &a = lt.isNullable() ? *lt.elem : lt;
        const TypeRef &b = rt.isNullable() ? *rt.elem : rt;
        bool eq = e.op == BinaryOp::Eq || e.op == BinaryOp::NotEq;
        if (!eq) {
            error(e.line, e.col, std::string("operator '") + sym + "' cannot use " +
                                     typeRefName(lt.isNullable() ? lt : rt) +
                                     ", which may be null: use 'x!', 'x ?" "? fallback', or check 'x != null' first");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        bool fits = a == b || (a.isNumeric() && b.isNumeric() && !(lt.isNullable() && rt.isNullable()));
        if (!fits) {
            error(e.line, e.col, std::string("operator '") + sym + "' requires matching types, but got " +
                                     typeRefName(lt) + " and " + typeRefName(rt));
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        return TypeRef::prim(TypeRef::Kind::Bool);
    }
    if (!isComparison(e.op)) {
        // string + string -> concatenation
        if (e.op == BinaryOp::Add && lt.kind == TypeRef::Kind::String &&
            rt.kind == TypeRef::Kind::String) {
            e.stringConcat = true;
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (!lt.isNumeric() || !rt.isNumeric()) {
            error(e.line, e.col, std::string("operator '") + sym +
                                     "' requires numeric operands, but got " +
                                     typeRefName(lt) + " and " + typeRefName(rt));
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        // Bitwise and shift operators are integer-only; `%` on floats is fmod.
        if (isIntOnly(e.op) && !(e.op == BinaryOp::Mod && lt.isNumeric() && rt.isNumeric()) &&
            (lt.kind != TypeRef::Kind::Int || rt.kind != TypeRef::Kind::Int)) {
            error(e.line, e.col, std::string("operator '") + sym +
                                     "' requires int operands, but got " +
                                     typeRefName(lt) + " and " + typeRefName(rt));
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        // A shift has the (promoted) type of its left operand, like C; shifting
        // by its width or more is undefined, so a constant count must be smaller.
        if (e.op == BinaryOp::Shl || e.op == BinaryOp::Shr) {
            TypeRef res = lt.numBits() < 32 ? TypeRef::prim(TypeRef::Kind::Int) : lt;
            if (auto *n = as<IntLiteralExpr>(e.right.get()); n && n->value >= res.numBits())
                error(e.right->line, e.right->col, "cannot shift " + aTypeName(res) + " by " + n->raw +
                                                       " bits (it has " + std::to_string(res.numBits()) +
                                                       "); shift a long instead, e.g. (1 as long) << " + n->raw);
            return res;
        }
        // Mixed numeric operands promote to the wider/float type, like C.
        return numericPromote(lt, rt);
    }

    bool ordered = e.op != BinaryOp::Eq && e.op != BinaryOp::NotEq;
    // `any == value` compares the boxed value (the other side is boxed).
    if (!ordered && (lt.isAny() || rt.isAny())) {
        if (isBoxable(lt) && isBoxable(rt)) return TypeRef::prim(TypeRef::Kind::Bool);
        error(e.line, e.col, "cannot compare " + typeRefName(lt) + " with " + typeRefName(rt));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    // Numeric comparisons allow mixed widths/signedness; otherwise types must match.
    if (lt.isNumeric() && rt.isNumeric()) {
        return TypeRef::prim(TypeRef::Kind::Bool);
    }
    if (lt != rt) {
        error(e.line, e.col, std::string("operator '") + sym +
                                 "' requires matching types, but got " +
                                 typeRefName(lt) + " and " + typeRefName(rt));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    // Strings order byte by byte (like Str.compare); enums by declaration order.
    if (ordered && !lt.isNumeric() && lt.kind != TypeRef::Kind::String &&
        !(lt.isNamed() && reg_->isEnum(lt.name))) {
        error(e.line, e.col, std::string("operator '") + sym +
                                 "' requires numbers, strings or enum values, but got " + typeRefName(lt));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return TypeRef::prim(TypeRef::Kind::Bool);
}

bool TypeChecker::isLvalue(const Expr &e) const {
    return as<const NameExpr>(&e) != nullptr ||
           as<const MemberExpr>(&e) != nullptr ||
           as<const DerefExpr>(&e) != nullptr ||
           as<const IndexExpr>(&e) != nullptr;
}

TypeRef TypeChecker::checkAddrOf(AddrOfExpr &e) {
    TypeRef t = checkExpr(*e.operand);
    if (t.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    if (!isLvalue(*e.operand)) {
        error(e.line, e.col, "'&' requires a variable, field, or dereference");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return TypeRef::pointer(t);
}

TypeRef TypeChecker::checkDeref(DerefExpr &e) {
    TypeRef t = checkExpr(*e.operand);
    if (t.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    if (!t.isPointer()) {
        error(e.line, e.col,
              "'*' requires a pointer operand, but got " + typeRefName(t));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return *t.elem; // an lvalue of the pointee type
}

TypeRef TypeChecker::checkCoalesce(CoalesceExpr &e) {
    TypeRef l = checkExpr(*e.left);
    TypeRef r = checkExpr(*e.right);
    if (l.isError() || r.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    // `null ?? b` -> b's type. Otherwise the left must be a nullable reference.
    if (l.kind == TypeRef::Kind::Null) return r;
    // `x ?? fallback` on a `T?`: a T when the fallback is one, else still a T?.
    if (l.isNullable()) {
        if (isAssignable(r, *l.elem)) return *l.elem;
        if (r == l) return l;
        error(e.line, e.col, "the fallback of '?" "?' must be " + aTypeName(*l.elem) + " or " +
                                 typeRefName(l) + ", but got " + typeRefName(r));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    bool leftNullable = l.isPointer() ||
                        (l.isNamed() && (reg_->isClass(l.name) || reg_->isInterface(l.name)));
    if (!leftNullable) {
        error(e.line, e.col, "the left of '?" "?' must be a nullable value "
                             "(T?, class, interface, or pointer), but got " + typeRefName(l));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (isAssignable(r, l)) return l;
    if (isAssignable(l, r)) return r;
    error(e.line, e.col, "'?" "?' branches have incompatible types " +
                             typeRefName(l) + " and " + typeRefName(r));
    return TypeRef::prim(TypeRef::Kind::Error);
}

TypeRef TypeChecker::checkUnary(UnaryExpr &e) {
    TypeRef t = checkExpr(*e.operand);
    if (t.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    if (e.op == UnaryOp::BitNot) {
        if (t.kind != TypeRef::Kind::Int) {
            error(e.line, e.col,
                  "operator '~' requires an int operand, but got " + typeRefName(t));
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        return TypeRef::prim(TypeRef::Kind::Int);
    }
    // UnaryOp::Not
    if (t.kind != TypeRef::Kind::Bool) {
        error(e.line, e.col,
              "operator '!' requires a bool operand, but got " + typeRefName(t));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return TypeRef::prim(TypeRef::Kind::Bool);
}

TypeRef TypeChecker::checkTernary(TernaryExpr &e) {
    // The expected type (a declared variable, parameter or return type) flows
    // into both branches: `return ok ? Result.Ok(x) : Result.Err(e)` infers both.
    const TypeRef *outer = expected_;
    TypeRef want = outer ? *outer : TypeRef::prim(TypeRef::Kind::Error);
    expected_ = nullptr;
    requireBool(*e.cond, "a ternary condition");
    // `x != null ? x + 1 : 0`: each branch sees what the condition proves.
    auto branch = [&](Expr &x, bool whenTrue) {
        std::vector<std::string> facts;
        nullFacts(*e.cond, whenTrue, facts);
        std::erase_if(facts, [&](const std::string &n) { return exprAssignsName(x, n); });
        pushNarrowing(facts);
        TypeRef t = outer ? checkExprExpect(x, want) : checkExpr(x);
        popNarrowing();
        return t;
    };
    TypeRef a = branch(*e.thenExpr, true);
    TypeRef b = branch(*e.elseExpr, false);
    if (a.isError() || b.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    // `ok ? 5 : null` is an int?.
    if (a.kind == TypeRef::Kind::Null && b.kind != TypeRef::Kind::Null)
        if (auto n = nullableOf(b); n && n->isNullable()) return *n;
    if (b.kind == TypeRef::Kind::Null && a.kind != TypeRef::Kind::Null)
        if (auto n = nullableOf(a); n && n->isNullable()) return *n;
    // Pick the common type of the two branches (handles `cond ? obj : null`).
    if (a == b) return a;
    if (isAssignable(b, a)) return a;
    if (isAssignable(a, b)) return b;
    if (outer && !want.isError() && isAssignable(a, want) && isAssignable(b, want)) return want;
    if (auto base = commonBase(a, b)) return *base;
    error(e.line, e.col, "ternary branches have incompatible types " +
                             typeRefName(a) + " and " + typeRefName(b));
    return TypeRef::prim(TypeRef::Kind::Error);
}

TypeRef TypeChecker::checkAs(AsExpr &e) {
    // `%{ c_expr %} as Type` — an inline C value adopts the annotated type.
    if (as<CBlockExpr>(e.operand.get())) {
        checkExpr(*e.operand); // marks in-scope locals used (inline C may read them)
        TypeRef *inner = &e.target;
        while (inner->isPointer() && inner->elem) inner = inner->elem.get();
        if (inner->isNamed()) {
            std::string fq = reg_->resolveType(inner->name, currentNs_);
            if (!fq.empty()) *inner = TypeRef::named(fq);
        }
        e.operand->type = e.target;
        return e.target;
    }
    // Canonicalize the target (resolving named parts and expanding aliases, looking
    // through any pointer wrappers like `Point*`).
    {
        bool ok = true;
        TypeRef c = reg_->resolveCanonical(e.target, currentNs_, ok);
        if (!ok) {
            checkExpr(*e.operand);
            error(e.line, e.col, reg_->typeProblem(e.target, currentNs_) + " in cast");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        e.target = c;
    }
    // The cast target guides inference: `new Array<auto>() as Array<int>`.
    TypeRef src = checkExprExpect(*e.operand, e.target);
    if (src.isError()) return e.target;

    // `any`: boxing is implicit (and allowed here too); unboxing is checked at run time.
    if (e.target.isAny()) {
        if (isBoxable(src)) return e.target;
        error(e.line, e.col, "a value of type " + typeRefName(src) + " cannot be stored in 'any'");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (src.isAny()) {
        // An object inside is checked against the interface at run time.
        if (e.target.isNamed() && reg_->isInterface(e.target.name)) return e.target;
        if (isBoxable(e.target) && e.target.kind != TypeRef::Kind::Null) return e.target;
        error(e.line, e.col, "cannot take a " + typeRefName(e.target) + " out of 'any'");
        return TypeRef::prim(TypeRef::Kind::Error);
    }

    // Pointer cast: between any pointer types, or from null (like a C cast).
    if (e.target.isPointer()) {
        if (src.isPointer() || src.kind == TypeRef::Kind::Null) return e.target;
        error(e.line, e.col, "cannot cast " + typeRefName(src) + " to a pointer type");
        return TypeRef::prim(TypeRef::Kind::Error);
    }

    bool srcEnum = src.isNamed() && reg_->isEnum(src.name);
    switch (e.target.kind) {
        case TypeRef::Kind::Int:
            if (src.isNumeric() || src.kind == TypeRef::Kind::Bool || srcEnum) return e.target;
            break;
        case TypeRef::Kind::Float:
        case TypeRef::Kind::Bool:
            if (src.isNumeric() || src.kind == TypeRef::Kind::Bool) return e.target;
            break;
        case TypeRef::Kind::String:
            if (src.kind == TypeRef::Kind::String || src.isBinary()) return e.target;
            break;
        case TypeRef::Kind::Binary:
            if (src.isBinary() || src.kind == TypeRef::Kind::String) return e.target;
            break;
        case TypeRef::Kind::Named: {
            // An integer ordinal -> enum value (`2 as Suit`).
            if (reg_->isEnum(e.target.name) && (src.kind == TypeRef::Kind::Int || srcEnum))
                return e.target;
            // Class<->class within one hierarchy, or class -> interface it implements.
            if (reg_->isClass(e.target.name) && src.isNamed() && reg_->isClass(src.name) &&
                (reg_->isSubclass(src.name, e.target.name) ||
                 reg_->isSubclass(e.target.name, src.name)))
                return e.target;
            // Between classes and interfaces in any direction: whatever the static
            // types cannot prove is checked at run time (a subclass may implement
            // an interface its base does not; an interface may hold any class).
            bool srcRef = src.isNamed() && (reg_->isClass(src.name) || reg_->isInterface(src.name));
            if (srcRef && reg_->isInterface(e.target.name)) return e.target;
            if (src.isNamed() && reg_->isInterface(src.name) && reg_->isClass(e.target.name))
                return e.target;
            if (src.kind == TypeRef::Kind::Null &&
                (reg_->isClass(e.target.name) || reg_->isInterface(e.target.name)))
                return e.target;
            break;
        }
        default:
            break;
    }
    // A conversion, as a call in the operand's place (the cast is then a no-op):
    // `price as float` is `price.toFloat()`, `19.99 as Decimal` is
    // `Decimal.from(19.99)`, `"42" as int` is `"42".toInt()`, `42 as string` is
    // `42.toString()` (std.types' methods for the built-in types).
    if (std::string method = conversionMethod(src, e.target); !method.empty()) {
        auto call = std::make_unique<CallExpr>();
        call->line = e.line;
        call->col = e.col;
        auto callee = std::make_unique<MemberExpr>();
        callee->line = e.line;
        callee->col = e.col;
        callee->member = method;
        if (method == "from") {
            auto owner = std::make_unique<NameExpr>();
            owner->name = e.target.name;
            owner->line = e.line;
            owner->col = e.col;
            callee->object = std::move(owner);
            call->args.push_back(std::move(e.operand));
        } else {
            callee->object = std::move(e.operand);
        }
        call->callee = std::move(callee);
        e.operand = std::move(call);
        TypeRef got = checkExpr(*e.operand);
        if (got.isError()) return TypeRef::prim(TypeRef::Kind::Error);
        return checkAs(e);
    }
    error(e.line, e.col, "cannot cast a value of type " + typeRefName(src) +
                             " to " + typeRefName(e.target));
    return TypeRef::prim(TypeRef::Kind::Error);
}

// The method a cast from `src` to `target` calls when it is a conversion rather
// than a cast Grav makes itself: a class's toInt/toLong/toFloat/toString/toBool
// to a built-in type; a class's static `from(x)` from anything it takes; and
// between strings and numbers or bools through std.types. "" when there is none.
std::string TypeChecker::conversionMethod(const TypeRef &src, const TypeRef &target) const {
    auto builtinName = [](const TypeRef &t) -> std::string {
        switch (t.kind) {
            case TypeRef::Kind::Int: return t.bits == 64 ? "toLong" : "toInt";
            case TypeRef::Kind::Float: return "toFloat";
            case TypeRef::Kind::String: return "toString";
            case TypeRef::Kind::Bool: return "toBool";
            default: return "";
        }
    };
    auto hasInstance = [&](const std::string &cls, const std::string &m) {
        for (const MethodInfo *x : reg_->findMethodsBySource(cls, m))
            if (!x->isStatic && x->paramTypes.empty()) return true;
        return false;
    };
    auto hasStatic = [&](const std::string &cls, const std::string &m) {
        for (const MethodInfo *x : reg_->findMethodsBySource(cls, m))
            if (x->isStatic && x->paramTypes.size() == 1) return true;
        return false;
    };
    std::string want = builtinName(target);
    if (src.isNamed() && reg_->isClass(src.name) && !want.empty()) {
        if (hasInstance(src.name, want)) return want;
        if (want == "toInt" && hasInstance(src.name, "toLong")) return "toLong";   // (then narrowed)
        return "";
    }
    if (target.isNamed() && reg_->isClass(target.name) && hasStatic(target.name, "from")) return "from";
    // Built-in to built-in: through the value's std.types class (`"42".toInt()`, `42.toString()`).
    if (!want.empty() && (src.kind == TypeRef::Kind::String || target.kind == TypeRef::Kind::String)) {
        for (const auto &owner : valueMethodClasses(src))
            if (hasStatic(owner, want) || (want != "toString" && !reg_->findMethodsBySource(owner, want).empty())) return want;
    }
    return "";
}

TypeRef TypeChecker::checkIs(IsExpr &e) {
    TypeRef src = checkExpr(*e.operand);
    // `x is int` / `x is string` / `x is MyClass` on an `any`: a run-time tag test.
    if (src.isAny()) {
        bool ok = true;
        TypeRef t = reg_->resolveCanonical(e.target, currentNs_, ok);
        if (!ok || !isBoxable(t) || t.kind == TypeRef::Kind::Null) {
            error(e.line, e.col, "'is' on an 'any' needs a type an 'any' can hold, got '" +
                                     typeRefName(e.target) + "'");
            return TypeRef::prim(TypeRef::Kind::Bool);
        }
        e.target = t;
        if (t.isNamed()) e.className = t.name;
        return TypeRef::prim(TypeRef::Kind::Bool);
    }
    if (!e.target.isNamed()) {
        error(e.line, e.col, "'is' expects a class name (or an 'any' on the left)");
        return TypeRef::prim(TypeRef::Kind::Bool);
    }
    std::string fq = reg_->resolveType(e.typeName, currentNs_);
    if (fq.empty() || !(reg_->isClass(fq) || reg_->isInterface(fq))) {
        error(e.line, e.col, "'is' expects a class or interface name, got '" + e.typeName + "'");
        return TypeRef::prim(TypeRef::Kind::Bool);
    }
    e.className = fq;
    if (!src.isError() && !(src.isNamed() && (reg_->isClass(src.name) || reg_->isInterface(src.name))))
        error(e.operand->line, e.operand->col,
              "'is' expects an object or interface value on the left, got " + typeRefName(src));
    return TypeRef::prim(TypeRef::Kind::Bool);
}

TypeRef TypeChecker::checkAwait(AwaitExpr &e) {
    TypeRef t = checkExpr(*e.operand);
    if (t.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    if (!t.isFuture()) {
        error(e.line, e.col,
              "'await' expects a Future (from an async call), but got " + typeRefName(t));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return *t.elem; // unwrap Future<T> -> T
}

// `EnumType.Member` — recognized when the whole expression is a name chain whose
// head is not a local and whose prefix resolves to an enum type.
std::optional<TypeRef> TypeChecker::tryEnumValue(MemberExpr &e) {
    auto chain = flattenNames(&e);
    if (!chain || chain->size() < 2) return std::nullopt;
    if (lookupLocal((*chain)[0]) != nullptr) return std::nullopt;
    std::string member = chain->back();
    std::string prefix = joinDots(*chain, chain->size() - 1);
    std::string enumFq = reg_->resolveType(prefix, currentNs_);
    if (enumFq.empty() || !reg_->isEnum(enumFq)) return std::nullopt;
    if (!reg_->hasEnumMember(enumFq, member)) {
        error(e.line, e.col,
              "enum '" + enumFq + "' has no member '" + member + "'");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    e.kind = MemberKind::EnumValue;
    e.qualified = enumFq;
    e.member = member;
    return TypeRef::named(enumFq);
}

TypeRef TypeChecker::checkIncDec(IncDecExpr &e) {
    TypeRef t = checkExpr(*e.target);
    if (t.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    if (auto *m = as<MemberExpr>(e.target.get()); m && as<CallExpr>(m->bound.get())) {
        error(e.line, e.col, "'++'/'--' on property '" + m->member + "' works only as a statement of its own, "
                             "not inside an expression");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (auto *n = as<NameExpr>(e.target.get()); n && isCapturedHere(n->name))
        error(e.line, e.col, "cannot modify captured variable '" + n->name +
                                 "' inside a lambda (it is called as a function, has its address taken, or has no type to share it by; use an object field)");
    if (!isLvalue(*e.target)) {
        error(e.line, e.col, "'++'/'--' requires a variable or field");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (!t.isNumeric()) {
        error(e.line, e.col,
              "'++'/'--' requires a numeric operand, but got " + typeRefName(t));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return t;
}

TypeRef TypeChecker::checkCast(CastExpr &e) {
    TypeRef src = checkExpr(*e.operand);
    if (src.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    bool ok = false;
    bool srcEnum = src.isNamed() && reg_->isEnum(src.name);
    switch (e.target.kind) {
        case TypeRef::Kind::Int:
            // enums lower to ints, so int(color) is allowed (e.g. for printing).
            ok = src.isNumeric() || src.kind == TypeRef::Kind::Bool || srcEnum;
            break;
        case TypeRef::Kind::Float:
        case TypeRef::Kind::Bool:
            ok = src.isNumeric() || src.kind == TypeRef::Kind::Bool;
            break;
        case TypeRef::Kind::String:
            ok = src.kind == TypeRef::Kind::String || src.isBinary();
            break;
        case TypeRef::Kind::Binary:
            ok = src.isBinary() || src.kind == TypeRef::Kind::String;
            break;
        default:
            ok = false;
    }
    if (!ok) {
        error(e.line, e.col, "cannot cast a value of type " + typeRefName(src) +
                                 " to " + typeRefName(e.target));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    return e.target;
}

TypeRef TypeChecker::checkSizeof(SizeofExpr &e) {
    // A bare type name (e.g. `sizeof(Point)`) parses as a NameExpr; promote it to
    // the type form when the name is a type/alias rather than a local variable.
    if (!e.isType && e.operand) {
        if (auto chain = flattenNames(e.operand.get())) {
            if (!lookupLocal((*chain)[0])) {
                std::string fq = reg_->resolveTypeOrAlias(joinDots(*chain, chain->size()),
                                                          currentNs_);
                if (!fq.empty()) {
                    e.isType = true;
                    e.target = TypeRef::named(joinDots(*chain, chain->size()));
                    e.operand.reset();
                }
            }
        }
    }
    if (e.isType) {
        bool ok = true;
        TypeRef c = reg_->resolveCanonical(e.target, currentNs_, ok);
        if (!ok) {
            error(e.line, e.col, "unknown type '" + typeRefName(e.target) + "' in sizeof");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        e.target = c;
    } else {
        TypeRef t = checkExpr(*e.operand);
        if (t.isVoid())
            error(e.line, e.col, "cannot take sizeof a void value");
    }
    return TypeRef::prim(TypeRef::Kind::Int);
}

// `[a, b]` where a collection class is expected (`let s: HashSet<int> = [1, 2]`):
// `(fn() -> C { let c = new C()  c.add(a)  c.add(b)  return c })()`, with the
// class's add / push / enqueue / pushBack method.
TypeRef TypeChecker::buildCollection(ArrayLiteralExpr &e, const TypeRef &type) {
    const MethodInfo *adder = collectionAdder(type);
    if (!adder) {
        error(e.line, e.col, "a [...] literal can build " + prettyNames(type.name) +
                                 " only if it has a constructor without parameters and add/push");
        for (auto &el : e.elements) checkExpr(*el);
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    int line = e.line, col = e.col;
    std::string var = "collection__" + std::to_string(matchCounter_++);
    auto name = [&] { auto n = std::make_unique<NameExpr>(); n->name = var; n->line = line; n->col = col; return n; };
    auto lam = std::make_unique<LambdaExpr>();
    lam->line = line; lam->col = col;
    lam->hasReturnType = true;
    lam->returnType = type;
    auto let = std::make_unique<LetStmt>();
    let->line = line; let->col = col;
    let->name = var;
    let->isConst = true;
    auto made = std::make_unique<NewExpr>();
    made->line = line; made->col = col;
    made->className = type.name;
    let->init = std::move(made);
    lam->body.statements.push_back(std::move(let));
    for (auto &el : e.elements) {
        auto callee = std::make_unique<MemberExpr>();
        callee->line = el->line; callee->col = el->col;
        callee->object = name();
        callee->member = adder->sourceName.empty() ? adder->name : adder->sourceName;
        auto call = std::make_unique<CallExpr>();
        call->line = el->line; call->col = el->col;
        call->callee = std::move(callee);
        call->args.push_back(std::move(el));
        auto st = std::make_unique<ExprStmt>();
        st->line = line; st->col = col;
        st->expr = std::move(call);
        lam->body.statements.push_back(std::move(st));
    }
    e.elements.clear();
    auto ret = std::make_unique<ReturnStmt>();
    ret->line = line; ret->col = col;
    ret->value = name();
    lam->body.statements.push_back(std::move(ret));
    auto call = std::make_unique<CallExpr>();
    call->line = line; call->col = col;
    call->callee = std::move(lam);
    e.built = std::move(call);
    return checkExpr(*e.built);
}

// The nearest class both `a` and `b` are (or derive from), if they share one.
std::optional<TypeRef> TypeChecker::commonBase(const TypeRef &a, const TypeRef &b) const {
    if (!a.isNamed() || !b.isNamed() || !reg_->isClass(a.name) || !reg_->isClass(b.name)) return std::nullopt;
    for (std::string cur = a.name; !cur.empty();) {
        if (reg_->isSubclass(b.name, cur)) return TypeRef::named(cur);
        const ClassInfo *ci = reg_->cls(cur);
        cur = ci ? ci->baseClass : "";
    }
    return std::nullopt;
}

TypeRef TypeChecker::checkArrayLiteral(ArrayLiteralExpr &e) {
    // With a known `T[N]` (a typed variable, parameter, field or return), every
    // element converts to T: `let shapes: Shape[2] = [new Square(1), new Circle(2)]`.
    const TypeRef *exp = expected_;
    expected_ = nullptr;
    if (exp && exp->isNamed() && reg_->isClass(exp->name)) return buildCollection(e, *exp);
    // Held as `any` (a list inside JSON-like data, or a rule list): an Array<any>,
    // not a fixed array, which an `any` cannot hold.
    if (exp && exp->isAny()) {
        TypeRef list = TypeRef::named("std.collections.Array");
        list.args.push_back(TypeRef::prim(TypeRef::Kind::Any));
        TypeRef inst = toCanonical(list);
        if (inst.isNamed() && reg_->isClass(inst.name)) return buildCollection(e, inst);
    }
    if (exp && exp->isArray() && !exp->isSlice() && exp->elem &&
        exp->arrayLen == static_cast<int>(e.elements.size()) && !e.elements.empty()) {
        const TypeRef &want = *exp->elem;
        for (size_t i = 0; i < e.elements.size(); ++i) {
            TypeRef et = checkExprExpect(*e.elements[i], want);
            if (!isAssignable(et, want))
                error(e.elements[i]->line, e.elements[i]->col,
                      "array element " + std::to_string(i + 1) + " has type " + typeRefName(et) +
                          ", but the array holds " + typeRefName(want));
        }
        return *exp;
    }
    if (e.elements.empty()) {
        error(e.line, e.col,
              "an empty array literal '[]' has no element type; "
              "give the variable an explicit `T[N]` type");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    TypeRef elem = checkExpr(*e.elements[0]);
    for (size_t i = 1; i < e.elements.size(); ++i) {
        TypeRef et = checkExpr(*e.elements[i]);
        // Unify toward a common element type, allowing upcasts in either direction.
        if (et.isError() || elem.isError()) continue;
        if (isAssignable(et, elem)) continue;
        if (isAssignable(elem, et)) { elem = et; continue; }
        if (auto base = commonBase(elem, et)) { elem = *base; continue; }
        error(e.elements[i]->line, e.elements[i]->col,
              "array element " + std::to_string(i + 1) + " has type " +
                  typeRefName(et) + ", incompatible with " + typeRefName(elem));
    }
    if (elem.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    return TypeRef::array(elem, static_cast<int>(e.elements.size()));
}

// `a[lo..hi]` (`..=` includes hi; a missing end means the start / the end):
// on a string, the bytes in that range; on a collection, its slice(lo, hi); on a
// fixed array, with constant bounds, a shorter fixed array. Bounds are clamped,
// like the collections' slice methods.
TypeRef TypeChecker::checkSlice(IndexExpr &e, const TypeRef &base) {
    auto lit = [&](long long v) {
        auto n = std::make_unique<IntLiteralExpr>();
        n->value = v;
        n->raw = std::to_string(v);
        n->line = e.line;
        n->col = e.col;
        return n;
    };
    bool openEnd = !e.sliceHi;
    if (!e.index) e.index = lit(0);
    if (!e.sliceHi) e.sliceHi = lit(2147483647);
    else if (e.sliceInclusive) { // hi + 1
        auto plus = std::make_unique<BinaryExpr>();
        plus->op = BinaryOp::Add;
        plus->line = e.sliceHi->line;
        plus->col = e.sliceHi->col;
        plus->left = std::move(e.sliceHi);
        plus->right = lit(1);
        e.sliceHi = std::move(plus);
    }
    e.more.clear();
    e.more.push_back(std::move(e.sliceHi));
    for (Expr *b : {e.index.get(), e.more[0].get()}) {
        TypeRef t = checkExpr(*b);
        if (!t.isError() && t.kind != TypeRef::Kind::Int)
            error(b->line, b->col, "a slice bound must be an int, but got " + typeRefName(t));
    }
    if (base.isError()) return base;
    if (base.kind == TypeRef::Kind::String) return base;
    if (base.isArray() && !base.isSlice()) {
        auto *lo = as<IntLiteralExpr>(e.index.get());
        long long hiV = 0;
        auto *hiLit = as<IntLiteralExpr>(e.more[0].get());
        auto *hiSum = as<BinaryExpr>(e.more[0].get());
        if (hiLit) hiV = openEnd ? base.arrayLen : hiLit->value;
        else if (hiSum && as<IntLiteralExpr>(hiSum->left.get()))
            hiV = static_cast<IntLiteralExpr *>(hiSum->left.get())->value + 1;
        if (!lo || (!hiLit && !(hiSum && as<IntLiteralExpr>(hiSum->left.get())))) {
            error(e.line, e.col, "a slice of a fixed-length array needs constant bounds (use Array<T> for others)");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        if (lo->value < 0 || hiV > base.arrayLen || lo->value >= hiV) {
            error(e.line, e.col, "the slice [" + std::to_string(lo->value) + ".." + std::to_string(hiV) +
                                     ") does not fit in " + typeRefName(base));
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        const TypeRef &el = *base.elem;
        if (!el.isNumeric() && el.kind != TypeRef::Kind::Bool && !(el.isNamed() && reg_->isEnum(el.name))) {
            error(e.line, e.col, "a fixed-length array slice copies numbers, booleans or enums; for " +
                                     typeRefName(el) + " elements use Array<T>.slice");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        e.more[0] = lit(hiV);
        return TypeRef::array(el, static_cast<int>(hiV - lo->value));
    }
    if (base.isNamed() && reg_->isClass(base.name)) {
        for (const MethodInfo *m : reg_->findMethodsBySource(base.name, "slice"))
            if (!m->isStatic && !m->isVariadic && m->paramTypes.size() == 2 && m->paramTypes[0].kind == TypeRef::Kind::Int &&
                m->paramTypes[1].kind == TypeRef::Kind::Int) {
                e.overloadClass = base.name;
                e.overloadMethod = m->name;
                return m->returnType;
            }
    }
    error(e.line, e.col, "cannot slice " + aTypeName(base) + " (strings, fixed arrays and classes with "
                                                            "slice(start, end) can be sliced)");
    return TypeRef::prim(TypeRef::Kind::Error);
}

TypeRef TypeChecker::checkIndex(IndexExpr &e) {
    TypeRef base = checkExpr(*e.base);
    if (e.isSlice) return checkSlice(e, base);
    if (auto ov = tryIndexOverload(e, base)) return *ov;
    if (!e.more.empty()) {
        error(e.more[0]->line, e.more[0]->col,
              "several indices need a class with an 'operator[]' taking them; arrays and pointers take one");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    TypeRef idx = checkExpr(*e.index);
    if (!idx.isError() && idx.kind != TypeRef::Kind::Int)
        error(e.index->line, e.index->col,
              "an array index must be int, but got " + typeRefName(idx));
    if (base.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    if (base.isArray() || base.isPointer()) return *base.elem; // an lvalue of the element type
    if (base.kind == TypeRef::Kind::String || base.isBinary()) return TypeRef::integer(8, true); // the byte at an index
    error(e.base->line, e.base->col,
          "cannot index a value of type " + typeRefName(base) +
              " (only arrays, strings, binary values and pointers are indexable)");
    return TypeRef::prim(TypeRef::Kind::Error);
}

// `x.m(args)` where x's type has no method m: an extension method `fn T.m(...)`,
// which the parser declared as the free function `__ext_m(self: T, ...)`. The call
// becomes `__ext_m(x, args)`, so overloads of it pick the receiver's type.
bool TypeChecker::useExtension(CallExpr &e, MemberExpr &mem, const TypeRef &objType) {
    std::string fn = "__ext_" + mem.member;
    std::string fq = reg_->resolveFunc(fn, currentNs_);
    // A generic extension (`fn Array<T>.groupBy<T, K>(...)`): a generic function,
    // whose type arguments the call infers, receiver first.
    if (fq.empty() && program_) {
        for (const auto &cand : nameCandidates(fn, currentNs_, program_->uses)) {
            auto g = program_->generics.functions.find(cand);
            if (g == program_->generics.functions.end()) continue;
            std::string base = objType.isNamed() ? objType.name : "";
            if (auto inst = program_->generics.instances.find(base); inst != program_->generics.instances.end())
                base = inst->second.first;
            auto simple = [](const std::string &n) { return n.substr(n.rfind('.') + 1); };
            bool fits = false;
            for (const auto &sig : g->second)
                if (!sig.params.empty() && sig.params[0].isNamed() && !base.empty() &&
                    simple(sig.params[0].name) == simple(base))
                    fits = true;
            if (!fits) continue;
            auto callee = std::make_unique<NameExpr>();
            callee->name = fn;
            callee->line = mem.line;
            callee->col = mem.col;
            e.args.insert(e.args.begin(), std::move(mem.object));
            e.callee = std::move(callee);
            return true;
        }
        return false;
    }
    if (fq.empty()) return false;
    // Only one for this receiver (a generic one is checked at the call).
    const auto &overloads = reg_->funcOverloads(fq);
    bool fits = overloads.empty();
    for (const auto &f : overloads)
        if (!f.paramTypes.empty() && isAssignable(objType, f.paramTypes[0])) fits = true;
    if (!fits) return false;
    auto callee = std::make_unique<NameExpr>();
    callee->name = fn;
    callee->line = mem.line;
    callee->col = mem.col;
    e.args.insert(e.args.begin(), std::move(mem.object));
    e.callee = std::move(callee);
    return true;
}

TypeRef TypeChecker::checkNew(NewExpr &e) {
    const TypeRef *expNew = expected_;
    expected_ = nullptr;
    std::string fq = reg_->resolveType(e.className, currentNs_);
    // A generic class constructed without (or with `auto`) type arguments.
    if (fq.empty() || !reg_->isClass(fq))
        if (auto r = tryInferNew(e, expNew)) return *r;
    if (fq.empty() || !reg_->isClass(fq)) {
        error(e.line, e.col, "cannot construct unknown class '" + e.className + "'");
        for (auto &a : e.args) checkExpr(*a);
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    e.className = fq;
    const ClassInfo *ci = reg_->cls(fq);
    if (ci->isAbstract) {
        error(e.line, e.col, "cannot instantiate abstract class '" + fq + "'");
    }
    int idx = resolveCtor(fq, e.args, e.line, e.col, "constructor of '" + fq + "'", e.spreadLast);
    e.ctorIndex = idx < 0 ? 0 : idx;
    if (idx >= 0 && idx < static_cast<int>(ci->ctors.size()) && ci->ctors[idx]->isPrivate && currentClass_ != fq)
        error(e.line, e.col, "the constructor of '" + fq + "' is private: only its own class can create one " +
                                 "(look for a static method that does)");
    // A data enum variant's constructor yields the enum (`Shape.Circle(1.0)` is a
    // Shape), so variants mix freely in arrays, returns and reassignments.
    if (ci->decl && ci->decl->variantTag >= 0 && !ci->baseClass.empty())
        return TypeRef::named(ci->baseClass);
    return TypeRef::named(fq);
}

TypeRef TypeChecker::checkStructLiteral(StructLiteralExpr &e) {
    std::string fq = reg_->resolveType(e.typeName, currentNs_);
    if (fq.empty() || !reg_->isStruct(fq)) {
        error(e.line, e.col, "'" + e.typeName + "' is not a struct type");
        for (auto &fi : e.fields) checkExpr(*fi.value);
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    e.typeName = fq;
    const StructInfo *si = reg_->strct(fq);

    std::vector<bool> seen(si->fields.size(), false);
    for (auto &fi : e.fields) {
        TypeRef vt = checkExpr(*fi.value);
        const FieldInfo *f = reg_->findStructField(fq, fi.name);
        if (!f) {
            error(fi.line, fi.col,
                  "struct '" + fq + "' has no field '" + fi.name + "'");
            continue;
        }
        size_t idx = static_cast<size_t>(f - si->fields.data());
        if (idx < seen.size()) {
            if (seen[idx])
                error(fi.line, fi.col, "field '" + fi.name + "' is set more than once");
            seen[idx] = true;
        }
        if (!isAssignable(vt, f->type))
            error(fi.value->line, fi.value->col,
                  "field '" + fi.name + "' expects " + typeRefName(f->type) +
                      ", but got " + typeRefName(vt));
    }
    for (size_t i = 0; i < si->fields.size(); ++i)
        if (!seen[i])
            error(e.line, e.col, "struct literal for '" + fq +
                                     "' is missing field '" + si->fields[i].name + "'");
    return TypeRef::named(fq);
}

// Validates already-evaluated argument types against a parameter list (no second
// pass over the argument expressions, so overload resolution doesn't double-report).
void TypeChecker::validateArgTypes(const std::vector<ExprPtr> &args,
                                   const std::vector<TypeRef> &argTypes,
                                   const std::vector<TypeRef> &params, bool variadic,
                                   int line, int col, const std::string &what) {
    if (variadic) {
        size_t fixed = params.empty() ? 0 : params.size() - 1;
        TypeRef elem = params.empty() ? TypeRef::prim(TypeRef::Kind::Error) : params.back();
        if (argTypes.size() < fixed)
            error(line, col, what + " expects at least " + std::to_string(fixed) +
                                 " argument(s), but got " + std::to_string(argTypes.size()));
        for (size_t i = 0; i < argTypes.size(); ++i) {
            const TypeRef &want = i < fixed ? params[i] : elem;
            if (!isAssignable(argTypes[i], want))
                error(args[i]->line, args[i]->col, "argument " + std::to_string(i + 1) +
                          " to " + what + " expects " + typeRefName(want) + ", but got " +
                          typeRefName(argTypes[i]) + nullHint(argTypes[i], want));
        }
        return;
    }
    if (argTypes.size() != params.size())
        error(line, col, what + " expects " + std::to_string(params.size()) +
                             " argument(s), but got " + std::to_string(argTypes.size()));
    size_t n = std::min(argTypes.size(), params.size());
    for (size_t i = 0; i < n; ++i)
        if (!isAssignable(argTypes[i], params[i]))
            error(args[i]->line, args[i]->col, "argument " + std::to_string(i + 1) + " to " +
                      what + " expects " + typeRefName(params[i]) + ", but got " +
                      typeRefName(argTypes[i]) + nullHint(argTypes[i], params[i]));
}

// Picks among a call's candidates by its arguments' types. Tiers: 0 the call's
// arity, exact; 1 its arity, assignable; 2 and 3 the same with left-out trailing
// parameters that have defaults. The first tier holding exactly one candidate wins,
// and within a tier one without a variadic parameter goes first, then the variadic
// one with the most parameters of its own. A variadic
// parameter left with nothing to collect gives way to a default as well: `f(1)` with
// `f(x: int, y: int = 0)` and `f(x: int, ...ys: int)` calls the first.
int TypeChecker::rankCandidates(const std::vector<CallCandidate> &cands, const std::vector<TypeRef> &argTypes,
                                bool &tied) const {
    int count[4] = {0, 0, 0, 0}, fixedCount[4] = {0, 0, 0, 0}, pick[4] = {-1, -1, -1, -1};
    const size_t n = argTypes.size();
    for (size_t k = 0; k < cands.size(); ++k) {
        const CallCandidate &c = cands[k];
        if (!c.takes) continue;
        bool ok = true, same = true;
        for (size_t i = 0; ok && i < n; ++i) {
            const TypeRef &want = c.param(i);
            if (argTypes[i] == want) continue;
            same = false;
            ok = isAssignable(argTypes[i], want);
        }
        if (!ok) continue;
        int tier = (c.variadic || c.params->size() == n ? 0 : 2) + (same ? 0 : 1);
        count[tier]++;
        if (!c.variadic) fixedCount[tier]++;
        else if (!fixedCount[tier] && pick[tier] >= 0) {
            // two variadic ones: the one with more parameters of its own, `f(a, ...xs)` before `f(...xs)`
            size_t have = cands[static_cast<size_t>(pick[tier])].params->size();
            if (c.params->size() < have) { --count[tier]; continue; }
            if (c.params->size() > have) count[tier] = 1;
        }
        if (!c.variadic || !fixedCount[tier]) pick[tier] = static_cast<int>(k);
    }
    tied = false;
    for (int tier = 0; tier < 4; ++tier) {
        if (!count[tier]) continue;
        if (tier < 2 && !fixedCount[tier])
            for (int d = 2; d <= tier + 2; ++d) {
                if (!fixedCount[d]) continue;
                bool nothing = true; // every variadic candidate here collects nothing
                for (const auto &c : cands) nothing = nothing && (!c.takes || !c.variadic || c.params->size() == n + 1);
                if (nothing && fixedCount[d] == 1) return pick[d];
                break;
            }
        if (count[tier] == 1 || fixedCount[tier] == 1) return pick[tier];
        tied = true;
        return -1;
    }
    return -1;
}

// How a [...] literal builds a collection of class `t`: its add / push / enqueue /
// pushBack method taking one element. Null when it cannot (no such method, or no
// constructor without parameters): a class that merely has an `add` is no collection.
const MethodInfo *TypeChecker::collectionAdder(const TypeRef &t) const {
    if (!t.isNamed()) return nullptr;
    const ClassInfo *ci = reg_->cls(t.name);
    if (!ci || (!ci->ctors.empty() && std::none_of(ci->ctors.begin(), ci->ctors.end(),
                                                   [](const ConstructorDecl *c) { return c->params.empty(); })))
        return nullptr;
    for (const char *name : {"add", "push", "enqueue", "pushBack"})
        for (const MethodInfo *m : reg_->findMethodsBySource(t.name, name))
            if (!m->isStatic && !m->isVariadic && m->paramTypes.size() == 1) return m;
    return nullptr;
}

TypeChecker::ArgShape TypeChecker::argShape(const Expr *a) {
    if (as<const ArrayLiteralExpr>(a)) return ArgShape::List;
    if (as<const LambdaExpr>(a)) return ArgShape::Lambda;
    if (auto *t = as<const TernaryExpr>(a)) { // `c ? [1] : [2]`, `c ? [1] : null`
        ArgShape x = argShape(t->thenExpr.get()), y = argShape(t->elseExpr.get());
        if (x == y || as<const NullLiteralExpr>(t->elseExpr.get())) return x;
        if (as<const NullLiteralExpr>(t->thenExpr.get())) return y;
    }
    return ArgShape::Own;
}

namespace {
void literalElements(Expr *a, std::vector<Expr *> &out) {
    if (auto *l = as<ArrayLiteralExpr>(a)) for (auto &el : l->elements) out.push_back(el.get());
    if (auto *t = as<TernaryExpr>(a)) { literalElements(t->thenExpr.get(), out); literalElements(t->elseExpr.get(), out); }
}
} // namespace

// The type of an expression looked at ahead of its real check (its errors are left to
// that one). Error for one whose type comes from where it is used.
TypeRef TypeChecker::peekType(Expr &e) {
    if (argShape(&e) != ArgShape::Own || takesTypeFromContext(e)) return TypeRef::prim(TypeRef::Kind::Error);
    size_t nErr = errors_.size(), nWarn = warnings_.size();
    TypeRef t = checkExpr(e);
    errors_.erase(errors_.begin() + static_cast<long>(nErr), errors_.end());
    warnings_.erase(warnings_.begin() + static_cast<long>(nWarn), warnings_.end());
    return t;
}

// An array literal or a lambda takes its type from the parameter it goes to. Among
// overloads: the one type at argument `i` that such a literal can become (a function
// type for a lambda; for a list, a fixed array or a class [...] can build). When a list
// could become several, an Array goes before a class built element by element, then its
// elements decide, then the overloads that are not variadic. Null when nothing decides
// (`several`: a list fits more than one): the literal then has the type it has by itself.
const TypeRef *TypeChecker::contextParam(Expr &arg, size_t i, const std::vector<CallCandidate> &cands, bool &several) {
    several = false;
    ArgShape shape = argShape(&arg);
    if (shape == ArgShape::Own) return nullptr;
    struct Fit {
        const TypeRef *type, *elem;
        bool fixed;
        bool array() const { return type->isArray() || isArrayClass(*type); }
    };
    std::vector<Fit> fits;
    for (const CallCandidate &c : cands) {
        if (!c.takes) continue;
        const TypeRef &t = c.param(i);
        const TypeRef *elem = nullptr;
        if (shape == ArgShape::Lambda) {
            if (!t.isFunction()) continue;
        } else if (t.isArray()) {
            elem = t.elem.get();
        } else {
            const MethodInfo *adder = collectionAdder(t);
            if (!adder) continue;
            elem = &adder->paramTypes[0];
        }
        bool have = false;
        for (Fit &f : fits) if (*f.type == t) { have = true; f.fixed = f.fixed || !c.variadic; }
        if (!have) fits.push_back({&t, elem, !c.variadic});
    }
    if (fits.empty()) return nullptr;
    if (fits.size() == 1) return fits[0].type;
    if (shape == ArgShape::Lambda) return nullptr;
    std::vector<Expr *> elements;
    literalElements(&arg, elements);
    std::vector<TypeRef> types;
    for (Expr *e : elements) types.push_back(peekType(*e));
    // (a fixed array only of the literal's own length)
    size_t length = as<ArrayLiteralExpr>(&arg) ? elements.size() : 0;
    std::vector<Fit> exact, usable;
    for (const Fit &f : fits) {
        bool ok = !f.type->isArray() || !length || f.type->arrayLen == static_cast<int>(length), same = true;
        for (const TypeRef &t : types) {
            if (t.isError() || !f.elem) continue;
            same = same && t == *f.elem;
            ok = ok && isAssignable(t, *f.elem);
        }
        if (ok) (same ? exact : usable).push_back(f);
    }
    auto plainArray = [](const Fit &f) { return f.fixed && f.array(); };
    if (std::any_of(exact.begin(), exact.end(), plainArray) || std::any_of(usable.begin(), usable.end(), plainArray))
        for (auto *v : {&exact, &usable}) std::erase_if(*v, [](const Fit &f) { return !f.array(); });
    std::vector<Fit> &best = exact.empty() ? usable : exact;
    // Among equals: not variadic, then an Array, then the fixed array the literal is by itself.
    auto prefer = [&](auto &&good) {
        if (best.size() > 1 && std::any_of(best.begin(), best.end(), good))
            std::erase_if(best, [&](const Fit &f) { return !good(f); });
    };
    prefer([](const Fit &f) { return f.fixed; });
    prefer([](const Fit &f) { return f.array(); });
    prefer([](const Fit &f) { return f.type->isArray(); });
    several = best.size() > 1;
    return best.size() == 1 ? best[0].type : nullptr;
}

bool TypeChecker::isArrayClass(const TypeRef &t) {
    return t.isNamed() && t.name.rfind("std.collections.Array$", 0) == 0;
}

// Checks the first `count` arguments of a call with several candidates. Those with a
// type of their own first: a list literal or a lambda then chooses only among the
// candidates that take the others. Returns the index of a list literal that fits several
// of them equally well (the call is ambiguous), or -1.
int TypeChecker::checkOverloadArgs(const std::vector<ExprPtr> &args, size_t count, const std::vector<CallCandidate> &cands,
                                   std::vector<TypeRef> &types) {
    types.reserve(args.size());
    bool literals = false;
    for (size_t i = 0; i < count; ++i) {
        bool own = argShape(args[i].get()) == ArgShape::Own;
        types.push_back(own ? checkExpr(*args[i]) : TypeRef::prim(TypeRef::Kind::Error));
        literals = literals || !own;
    }
    if (!literals) return -1;
    std::vector<CallCandidate> left = cands;
    auto keep = [&](auto &&fits) { // (unless that leaves none: the call is then reported as it stands)
        if (std::any_of(left.begin(), left.end(), [&](const CallCandidate &c) { return c.takes && fits(c); }))
            for (CallCandidate &c : left) c.takes = c.takes && fits(c);
    };
    keep([&](const CallCandidate &c) {
        for (size_t i = 0; i < count; ++i) if (!isAssignable(types[i], c.param(i))) return false;
        return true;
    });
    int tied = -1;
    for (size_t i = 0; i < count; ++i) {
        if (argShape(args[i].get()) == ArgShape::Own) continue;
        bool several = false;
        if (const TypeRef *want = contextParam(*args[i], i, left, several)) {
            types[i] = checkExprExpect(*args[i], *want);
            keep([&](const CallCandidate &c) { return c.param(i) == *want; });
            continue;
        }
        if (!several) { types[i] = checkExpr(*args[i]); continue; }
        // (its elements' own errors are reported; `[]` having no type by itself is not one)
        std::vector<Expr *> elements;
        literalElements(args[i].get(), elements);
        size_t before = errors_.size();
        for (Expr *e : elements) checkExpr(*e);
        if (errors_.size() == before && tied < 0) tied = static_cast<int>(i);
    }
    return tied;
}

// `f()` where several overloads fit with their defaults alone: the one whose default is a
// list literal for an Array, where the others build another class from theirs. Or -1.
int TypeChecker::arrayDefault(const std::vector<CallCandidate> &cands, const std::vector<ParamList> &pls,
                              const std::vector<TypeRef> &argTypes) const {
    const size_t n = argTypes.size();
    std::vector<size_t> exact, usable;
    for (size_t k = 0; k < cands.size(); ++k) {
        const CallCandidate &c = cands[k];
        if (!c.takes) continue;
        bool ok = true, same = true;
        for (size_t i = 0; ok && i < n; ++i) {
            same = same && argTypes[i] == c.param(i);
            ok = isAssignable(argTypes[i], c.param(i));
        }
        if (!ok) continue;
        if (c.variadic || c.params->size() <= n) return -1;
        (same ? exact : usable).push_back(k);
    }
    const std::vector<size_t> &fit = exact.empty() ? usable : exact;
    int found = -1;
    for (size_t k : fit) {
        if (cands[k].params->size() != n + 1 || argShape(pls[k].defaults[n].get()) != ArgShape::List) return -1;
        if (!isArrayClass(cands[k].params->back())) continue;
        if (found >= 0) return -1;
        found = static_cast<int>(k);
    }
    return found;
}

// `f(null)` with `f(xs: Array<any>)` and `f(...xs: any)`: the null is the list, which
// may not be what was meant.
void TypeChecker::warnNullList(const std::vector<CallCandidate> &cands, size_t chosen, const std::vector<ExprPtr> &args,
                               const std::vector<TypeRef> &argTypes, const std::string &what) {
    size_t n = argTypes.size();
    if (!n || argTypes[n - 1].kind != TypeRef::Kind::Null || cands[chosen].variadic) return;
    const TypeRef &list = cands[chosen].param(n - 1);
    if (!collectionAdder(list)) return;
    for (const CallCandidate &c : cands) {
        if (!c.takes || !c.variadic || c.params->size() != n || c.params->back() == list) continue;
        bool ok = true;
        for (size_t i = 0; ok && i < n; ++i) ok = isAssignable(argTypes[i], c.param(i));
        if (!ok) continue;
        std::string one = typeRefName(c.params->back()), l = typeRefName(list);
        warn(args[n - 1]->line, args[n - 1]->col, "this null is taken for the whole list (" + l + "), not as one argument of the "
             "variadic " + what + ": write `null as " + l + "` or `null as " + one + "` to say which");
        return;
    }
}

// The element type a spread argument `...xs` provides: a fixed array, a variadic
// parameter, or an Array (a class holding `data: T*` and `len: int`) named by a
// variable. Error type when it cannot be spread.
TypeRef TypeChecker::spreadElement(Expr &arg) {
    TypeRef t = checkExpr(arg);
    if (t.isError()) return t;
    if (t.isArray() && t.elem) return *t.elem;
    if (t.isNamed() && reg_->isClass(t.name)) {
        const FieldInfo *data = reg_->findField(t.name, "data");
        const FieldInfo *len = reg_->findField(t.name, "len");
        if (data && len && data->type.isPointer() && data->type.elem && len->type.kind == TypeRef::Kind::Int) {
            if (as<NameExpr>(&arg)) return *data->type.elem;
            error(arg.line, arg.col, "spread an Array through a variable: `let xs = ...` then `f(...xs)`");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
    }
    error(arg.line, arg.col, "cannot spread " + aTypeName(t) + " (arrays, Array<T> and variadic parameters can be)");
    return TypeRef::prim(TypeRef::Kind::Error);
}

// An argument's type for a "matches (...)" list; a list literal nothing decided has none.
std::string TypeChecker::argName(const TypeRef &t) { return t.isError() ? "[...]" : typeRefName(t); }

int TypeChecker::resolveSpread(const std::vector<const std::vector<TypeRef> *> &sigs, std::vector<ExprPtr> &args,
                               int line, int col, const std::string &what) {
    for (const auto &a : args)
        if (as<const NamedArgExpr>(a.get())) {
            error(line, col, "in the call to " + what + ": a function with a variadic parameter takes no named arguments");
            checkArgValues(args);
            return -1;
        }
    // The array goes in the variadic parameter's place, maybe after some of its other
    // arguments (`f(a, b, ...rest)` with `f(...xs)`).
    std::vector<int> fits;
    std::vector<CallCandidate> takers;
    for (size_t k = 0; k < sigs.size(); ++k)
        if (sigs[k] && !sigs[k]->empty() && sigs[k]->size() <= args.size()) {
            fits.push_back(static_cast<int>(k));
            takers.push_back({sigs[k], true, true});
        }
    if (fits.empty()) {
        error(line, col, "'...' spreads into a variadic parameter, and " + what + " has none in that position");
        checkArgValues(args);
        return -1;
    }
    size_t last = args.size() - 1;
    // The call passes the array as it is only when nothing goes before its elements and
    // they need no conversion.
    auto chosen = [&](size_t f, const TypeRef &el) {
        args[last]->copiedSpread = takers[f].params->size() != args.size() || el != takers[f].params->back();
        return fits[f];
    };
    if (fits.size() > 1) { // several: the types decide, an exact match first
        std::vector<TypeRef> types;
        int several = checkOverloadArgs(args, last, takers, types);
        types.push_back(spreadElement(*args[last]));
        for (size_t i = 0; i < types.size(); ++i) if (types[i].isError() && static_cast<int>(i) != several) return -1;
        // Those with the most parameters of their own go first (`f(a, ...xs)` before `f(...xs)`).
        std::vector<size_t> best;
        for (size_t size = several < 0 ? args.size() : 0; best.empty() && size > 0; --size) {
            std::vector<size_t> usable;
            for (size_t f = 0; f < fits.size(); ++f) {
                if (takers[f].params->size() != size) continue;
                bool ok = true, same = true;
                for (size_t i = 0; ok && i <= last; ++i) {
                    ok = isAssignable(types[i], takers[f].param(i));
                    same = same && types[i] == takers[f].param(i);
                }
                if (ok) (same ? best : usable).push_back(f);
            }
            if (best.empty()) best = usable;
        }
        if (best.size() == 1) return chosen(best[0], types[last]);
        std::string got;
        for (size_t i = 0; i < types.size(); ++i) got += (i ? ", " : "") + std::string(i == last ? "..." : "") + argName(types[i]);
        error(line, col, std::string(best.empty() && several < 0 ? "no overload of " : "ambiguous call to ") + what + " matches (" + got + ")");
        return -1;
    }
    for (size_t i = 0; i < last; ++i) {
        const TypeRef &want = takers[0].param(i);
        TypeRef at = checkExprExpect(*args[i], want);
        if (!isAssignable(at, want))
            error(args[i]->line, args[i]->col, "argument " + std::to_string(i + 1) + " expects " + typeRefName(want) +
                                                   ", but got " + typeRefName(at) + nullHint(at, want));
    }
    TypeRef el = spreadElement(*args[last]);
    const TypeRef &want = takers[0].params->back();
    if (!isAssignable(el, want))
        error(args[last]->line, args[last]->col, "the spread elements are " + typeRefName(el) + ", but " + what +
                                                     " takes " + typeRefName(want));
    return chosen(0, el);
}

// Resolves a call to a free function, choosing among overloads of the name.
TypeRef TypeChecker::resolveFreeCall(CallExpr &e, const std::string &fnFq) {
    const std::vector<FunctionInfo> &cands = reg_->funcOverloads(fnFq);
    if (e.spreadLast) { // `f(a, ...xs)`
        std::vector<const std::vector<TypeRef> *> sigs;
        for (const auto &c : cands) sigs.push_back(c.isVariadic ? &c.paramTypes : nullptr);
        int k = resolveSpread(sigs, e.args, e.line, e.col, "'" + fnFq + "'");
        if (k < 0) return TypeRef::prim(TypeRef::Kind::Error);
        const FunctionInfo &fi = cands[static_cast<size_t>(k)];
        e.kind = CallKind::FreeFunction;
        e.targetName = fnFq;
        e.resolvedOverload = fi.overloadIndex;
        return fi.returnType; // (an async function has no variadic parameter)
    }
    const FunctionInfo *fi = nullptr;
    std::vector<ParamList> pls;
    int done = -1;
    // (one function given every argument by position: nothing to match up)
    if (cands.size() != 1 || cands[0].isVariadic || cands[0].paramTypes.size() != e.args.size() || hasNamedArg(e.args)) {
        for (const auto &c : cands)
            pls.push_back(c.decl ? paramList(c.decl->params, Registry::namespaceOf(fnFq)) : ParamList{c.paramNames, std::vector<std::shared_ptr<Expr>>(c.paramNames.size()), c.isVariadic, ""});
        std::vector<const std::vector<TypeRef> *> types;
        if (hasNamedArg(e.args))
            for (const auto &c : cands) types.push_back(&c.paramTypes);
        candTypes_ = types.empty() ? nullptr : &types;
        done = completeArgs(e.args, pls, e.line, e.col, "function '" + fnFq + "'", true);
        candTypes_ = nullptr;
        if (done == -2) {
            checkArgValues(e.args);
            return TypeRef::prim(TypeRef::Kind::Error);
        }
    }
    // The only one, or the only one that takes these arguments by name and count (its
    // defaults now among them).
    if (cands.size() == 1) fi = &cands[0];
    else if (done >= 0) fi = &cands[static_cast<size_t>(done)];
    std::vector<TypeRef> argTypes;
    argTypes.reserve(e.args.size());
    if (fi) {
        const auto &ps = fi->paramTypes;
        for (size_t i = 0; i < e.args.size(); ++i) {
            const TypeRef *want = i < ps.size() ? &ps[i] : fi->isVariadic && !ps.empty() ? &ps.back() : nullptr;
            argTypes.push_back(want ? checkExprExpect(*e.args[i], *want) : checkExpr(*e.args[i]));
        }
    } else {
        const size_t given = e.args.size();
        std::vector<CallCandidate> cs;
        cs.reserve(cands.size());
        for (size_t k = 0; k < cands.size(); ++k) {
            size_t np = cands[k].paramTypes.size();
            bool takes = cands[k].isVariadic ? given + 1 >= np
                                             : np == given || (done == -3 && np > given && defaultsFrom(pls[k], given));
            cs.push_back({&cands[k].paramTypes, cands[k].isVariadic, takes});
        }
        const int several = checkOverloadArgs(e.args, given, cs, argTypes);
        bool tied = several >= 0;
        int k = tied ? -1 : rankCandidates(cs, argTypes, tied);
        if (tied && several < 0 && done == -3) k = arrayDefault(cs, pls, argTypes);
        if (k < 0) {
            std::string got, options;
            for (size_t i = 0; i < argTypes.size(); ++i) got += (i ? ", " : "") + argName(argTypes[i]);
            for (const auto &c : cands)
                options += "\n    " + fnFq + signatureText(c.paramNames, c.paramTypes, c.returnType, c.isVariadic);
            error(e.line, e.col, std::string(tied ? "ambiguous call to '" : "no overload of '") + fnFq + "' matches (" + got +
                                     ")" + (tied ? "" : listHint(cs, e.args, argTypes)) + "; candidates are:" + options);
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        warnNullList(cs, static_cast<size_t>(k), e.args, argTypes, "'" + fnFq + "'");
        fi = &cands[static_cast<size_t>(k)];
        if (!fi->isVariadic && fi->paramTypes.size() > given) {   // chosen with its defaults
            fillDefaults(e.args, pls[static_cast<size_t>(k)], e.line, e.col);
            for (size_t i = given; i < e.args.size(); ++i) argTypes.push_back(checkExprExpect(*e.args[i], fi->paramTypes[i]));
        }
    }
    e.kind = CallKind::FreeFunction;
    e.targetName = fnFq;
    e.resolvedOverload = fi->overloadIndex;
    validateArgTypes(e.args, argTypes, fi->paramTypes, fi->isVariadic, e.line, e.col,
                     "function '" + fnFq +
                         signatureText(fi->paramNames, fi->paramTypes, fi->returnType, fi->isVariadic) + "'");
    return fi->isAsync ? TypeRef::future(fi->returnType) : fi->returnType;
}

// Resolves `super(...)` and `super.method(...)`. Returns nullopt when the call
// is not a super-call (so the normal resolution path runs).
std::optional<TypeRef> TypeChecker::checkSuperCall(CallExpr &e) {
    const ClassInfo *ci = currentClass_.empty() ? nullptr : reg_->cls(currentClass_);
    std::string parent = ci ? ci->baseClass : "";

    // super(...) — parent constructor.
    if (as<SuperExpr>(e.callee.get())) {
        if (!ci || parent.empty()) {
            error(e.line, e.col, "'super(...)' requires a parent class (extends ...)");
            for (auto &a : e.args) checkExpr(*a);
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        if (!inConstructor_) {
            error(e.line, e.col, "'super(...)' can only be called from a constructor");
            for (auto &a : e.args) checkExpr(*a);
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        int idx = resolveCtor(parent, e.args, e.line, e.col, "parent constructor '" + parent + "'", e.spreadLast);
        e.resolvedOverload = idx < 0 ? 0 : idx;
        e.kind = CallKind::SuperConstructor;
        e.ownerClass = parent;
        return TypeRef::prim(TypeRef::Kind::Void);
    }

    // super.method(...) — parent method, dispatched statically to the parent impl.
    auto *mem = as<MemberExpr>(e.callee.get());
    if (!mem || !as<SuperExpr>(mem->object.get())) return std::nullopt;
    if (!ci || parent.empty()) {
        error(e.line, e.col, "'super' requires a parent class (extends ...)");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    std::vector<const MethodInfo *> cands;
    bool statics = false;
    for (const MethodInfo *c : reg_->findMethodsBySource(parent, mem->member)) {
        if (!c->isStatic && c->hasBody) cands.push_back(c);
        if (c->isStatic) statics = true;
    }
    if (cands.empty() && statics) {
        // `super.make()` for a static method: the parent's, as `Parent.make()`.
        auto name = std::make_unique<NameExpr>();
        name->line = mem->object->line;
        name->col = mem->object->col;
        name->name = parent;
        mem->object = std::move(name);
        return std::nullopt;
    }
    if (!inStatic_) captureSelf();
    if (cands.empty()) {
        error(mem->line, mem->col, "parent class '" + parent + "' has no method '" +
                                       mem->member + "'");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    const MethodInfo *mi = resolveMethodOverload(cands, e.args, e.line, e.col,
                                                 "parent method '" + parent + "." + mem->member + "'", nullptr, e.spreadLast);
    if (!mi) return TypeRef::prim(TypeRef::Kind::Error);
    e.kind = CallKind::SuperMethod;
    e.methodName = mi->name;
    e.ownerClass = mi->definingClass; // class whose C function we call directly
    if (mi->returnsSelf) {                // the receiver is self: this class
        TypeRef own = TypeRef::named(currentClass_);
        return mi->returnType.isNullable() ? TypeRef::nullable(own) : own;
    }
    return mi->returnType;
}

TypeRef TypeChecker::checkCall(CallExpr &e) {
    // The expected result type (for inferring generic arguments) applies to this
    // call only, not to anything nested inside it.
    const TypeRef *expCall = expected_;
    expected_ = nullptr;
    // `super(...)` — delegate to the parent constructor; `super.m(...)` — call the
    // parent's method implementation directly (non-virtual).
    if (auto sup = checkSuperCall(e)) return *sup;

    // A local/global holding a function value shadows functions and builtins.
    if (auto *name = as<NameExpr>(e.callee.get())) {
        LocalVar *lv = lookupLocal(name->name);
        const GlobalInfo *gv = nullptr;
        if (!lv)
            if (std::string g = reg_->resolveGlobal(name->name, currentNs_); !g.empty())
                gv = reg_->global(g);
        if ((lv && lv->type.isFunction()) || (gv && gv->type.isFunction())) {
            if (lv && lv->withDefaults) {   // `f(1)`, `f(1, y: 5)`: its defaults and names
                lv->used = true;
                ParamList pl = paramList(lv->withDefaults->params, currentNs_);
                if (completeArgs(e.args, {pl}, e.line, e.col, "'" + name->name + "'") == -2) {
                    checkArgValues(e.args);
                    return TypeRef::prim(TypeRef::Kind::Error);
                }
            }
            TypeRef ft = checkExpr(*e.callee);
            return checkFnValueCall(e, ft);
        }
    }
    // Free function or builtin: callee is a bare name.
    if (auto *name = as<NameExpr>(e.callee.get())) {
        if (name->name == "print" || name->name == "println") {
            e.kind = CallKind::Builtin;
            e.targetName = "print";   // println is an alias (print already newlines)
            std::vector<TypeRef> argTypes;
            for (auto &a : e.args) argTypes.push_back(checkExpr(*a));
            if (argTypes.size() != 1) {
                error(e.line, e.col, name->name + " expects exactly 1 argument");
            } else if (!argTypes[0].isError() && !isDisplayable(argTypes[0]) &&
                       !argTypes[0].isBinary()) {
                error(e.args[0]->line, e.args[0]->col,
                      name->name + " cannot display a value of type " + typeRefName(argTypes[0]));
            }
            return TypeRef::prim(TypeRef::Kind::Void);
        }
        // Library-internal reference counting for values kept in raw buffers:
        // __retain(x) is x with one more reference, __release(x) drops one.
        // Both do nothing for non-reference types (so they work in generic code).
        if ((name->name == "__retain" || name->name == "__release" || name->name == "__visit") && e.args.size() == 1) {
            e.kind = CallKind::Builtin;
            e.targetName = name->name;
            TypeRef t = checkExpr(*e.args[0]);
            return name->name == "__retain" ? t : TypeRef::prim(TypeRef::Kind::Void);
        }
        // __memOf(x): the bytes of a counted string x holds (string or any), 0 for
        // anything else (objects are counted by Mem's walk): for containers' __bytesExtra.
        if (name->name == "__memOf" && e.args.size() == 1) {
            e.kind = CallKind::Builtin;
            e.targetName = name->name;
            checkExpr(*e.args[0]);
            return TypeRef::integer(64, false);
        }
        if (name->name == "__fmt" && e.args.size() == 2 && as<StringLiteralExpr>(e.args[1].get())) {
            // `${x:spec}` (lexer-made): the spec's type letter must suit the value.
            e.kind = CallKind::Builtin;
            e.targetName = "__fmt";
            TypeRef t = checkExpr(*e.args[0]);
            e.args[1]->type = TypeRef::prim(TypeRef::Kind::String);
            const std::string &spec = static_cast<StringLiteralExpr *>(e.args[1].get())->value;
            char kind = spec.empty() ? 0 : spec.back();
            bool intOnly = std::string("xXob").find(kind) != std::string::npos && kind;
            bool numOnly = std::string("dfe%").find(kind) != std::string::npos && kind;
            if (!t.isError() && ((intOnly && t.kind != TypeRef::Kind::Int) || (numOnly && !t.isNumeric())))
                error(e.args[0]->line, e.args[0]->col, "format '" + spec + "' needs " +
                                                           (intOnly ? "an integer" : "a number") + ", but got " + aTypeName(t));
            if (!t.isError() && kind == 'd' && t.kind != TypeRef::Kind::Int)
                error(e.args[0]->line, e.args[0]->col, "format 'd' needs an integer, but got " + aTypeName(t));
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "__unwrap" && e.args.size() == 1) return checkUnwrap(e);
        if (name->name == "__repr" && e.args.size() == 1) {
            // Internal (collection toString): a value as text, strings quoted.
            e.kind = CallKind::Builtin;
            e.targetName = "__repr";
            checkExpr(*e.args[0]);
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "__show" && e.args.size() == 1) {
            // Internal (generated data-enum toString): any value as text; values
            // that cannot be boxed show their type name.
            e.kind = CallKind::Builtin;
            e.targetName = "__show";
            checkExpr(*e.args[0]);
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "assertEq") {
            // assertEq(actual, expected[, message]) — reports both values on failure.
            e.kind = CallKind::Builtin;
            e.targetName = "assertEq";
            if (e.args.size() < 2 || e.args.size() > 3) {
                error(e.line, e.col, "assertEq expects (actual, expected[, message])");
                for (auto &a : e.args) checkExpr(*a);
                return TypeRef::prim(TypeRef::Kind::Void);
            }
            TypeRef a = checkExpr(*e.args[0]);
            TypeRef b = checkExprExpect(*e.args[1], a);
            if (!a.isError() && !b.isError() && !(isBoxable(a) && isBoxable(b)) &&
                !(a == b))
                error(e.line, e.col, "assertEq cannot compare " + typeRefName(a) + " with " + typeRefName(b));
            if (e.args.size() == 3) {
                TypeRef m = checkExpr(*e.args[2]);
                if (!m.isError() && m.kind != TypeRef::Kind::String)
                    error(e.args[2]->line, e.args[2]->col, "assertEq message must be a string");
            }
            return TypeRef::prim(TypeRef::Kind::Void);
        }
        if (name->name == "exit" || name->name == "panic" || name->name == "assert") {
            e.kind = CallKind::Builtin;
            e.targetName = name->name;
            // exit(int), panic(string), assert(bool[, string])
            TypeRef::Kind want = name->name == "exit" ? TypeRef::Kind::Int
                                : name->name == "panic" ? TypeRef::Kind::String
                                                        : TypeRef::Kind::Bool;
            size_t maxArgs = name->name == "assert" ? 2 : 1;
            if (e.args.empty() || e.args.size() > maxArgs) {
                error(e.line, e.col, name->name + " expects 1" +
                                         (name->name == "assert" ? " or 2 argument(s)" : " argument"));
            } else {
                TypeRef t = checkExpr(*e.args[0]);
                if (!t.isError() && t.kind != want)
                    error(e.args[0]->line, e.args[0]->col,
                          name->name + " expects " + typeRefName(TypeRef::prim(want)) +
                              ", got " + typeRefName(t));
                if (e.args.size() == 2) checkExpr(*e.args[1]); // assert message
            }
            return TypeRef::prim(TypeRef::Kind::Void);
        }
        if (name->name == "cwd") {
            e.kind = CallKind::Builtin;
            e.targetName = "cwd";
            if (!e.args.empty()) error(e.line, e.col, "cwd expects no arguments");
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "env") {
            e.kind = CallKind::Builtin;
            e.targetName = "env";
            if (e.args.size() != 1) error(e.line, e.col, "env expects 1 argument (a name)");
            else {
                TypeRef t = checkExpr(*e.args[0]);
                if (!t.isError() && t.kind != TypeRef::Kind::String)
                    error(e.args[0]->line, e.args[0]->col, "env expects a string name");
            }
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "nameof" && e.args.size() == 1) {
            // `nameof(T)`: the type's fully-qualified name, fixed at compile time
            // ("app.Mailer", "int"); in generic code, the type T stands for. Only
            // when the argument names a type: otherwise it is an ordinary call.
            static const std::unordered_set<std::string> prims = {
                "int", "long", "uint", "ulong", "byte", "float", "double", "float32", "float64",
                "bool", "string", "binary", "any", "int64", "unsigned"};
            if (auto chain = flattenNames(e.args[0].get())) {
                std::string written = joinDots(*chain, chain->size());
                std::string fq = lookupLocal(written) ? "" : reg_->resolveTypeOrAlias(written, currentNs_);
                if (fq.empty() && chain->size() == 1 && prims.count(written) && !lookupLocal(written)) fq = written;
                if (!fq.empty()) {
                    e.kind = CallKind::Builtin;
                    e.targetName = "nameof";
                    e.ownerClass = fq;
                    return TypeRef::prim(TypeRef::Kind::String);
                }
            }
            if (reg_->resolveFunc("nameof", currentNs_).empty()) {
                error(e.args[0]->line, e.args[0]->col,
                      "nameof expects a type, as in nameof(User) (a generic one with its arguments: nameof(T) inside generic code)");
                return TypeRef::prim(TypeRef::Kind::Error);
            }
        }
        if (name->name == "reflect") {
            // `reflect(User)`: the class's ClassInfo (std.core), for a class named here.
            e.kind = CallKind::Builtin;
            e.targetName = "reflect";
            const std::string info = "std.core.ClassInfo";
            if (e.args.size() != 1) {
                error(e.line, e.col, "reflect expects one class name, as in reflect(User)");
                return TypeRef::prim(TypeRef::Kind::Error);
            }
            auto chain = flattenNames(e.args[0].get());
            std::string fq = chain ? reg_->resolveType(joinDots(*chain, chain->size()), currentNs_) : "";
            if (fq.empty() || !reg_->isClass(fq)) {
                std::string written = chain ? joinDots(*chain, chain->size()) : "";
                error(e.args[0]->line, e.args[0]->col,
                      chain && fq.empty() ? "reflect: there is no class '" + written + "'"
                                          : "reflect expects a class name, as in reflect(User)");
                return TypeRef::prim(TypeRef::Kind::Error);
            }
            if (!reg_->isClass(info)) {
                error(e.line, e.col, "reflect needs the standard library's ClassInfo: import \"std\"");
                return TypeRef::prim(TypeRef::Kind::Error);
            }
            e.ownerClass = fq;
            return TypeRef::named(info);
        }
        if (name->name == "typename") {
            e.kind = CallKind::Builtin;
            e.targetName = "typename";
            if (e.args.size() != 1) {
                error(e.line, e.col, "typename expects exactly 1 argument");
            } else {
                TypeRef t = checkExpr(*e.args[0]);
                if (!t.isError() && !t.isAny() && !(t.isNamed() && reg_->isClass(t.name)))
                    error(e.args[0]->line, e.args[0]->col,
                          "typename expects a class instance or an any, got " + typeRefName(t));
            }
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "isInstance") {
            e.kind = CallKind::Builtin;
            e.targetName = "isInstance";
            if (e.args.size() != 2) {
                error(e.line, e.col, "isInstance expects (instance, Type)");
                return TypeRef::prim(TypeRef::Kind::Bool);
            }
            TypeRef obj = checkExpr(*e.args[0]);
            if (!obj.isError() && !(obj.isNamed() && reg_->isClass(obj.name)))
                error(e.args[0]->line, e.args[0]->col,
                      "isInstance expects a class instance as the first argument");
            // Second argument names a type, not a value.
            auto chain = flattenNames(e.args[1].get());
            std::string typeFq = chain ? reg_->resolveType(joinDots(*chain, chain->size()), currentNs_) : "";
            if (typeFq.empty() || !reg_->isClass(typeFq)) {
                error(e.args[1]->line, e.args[1]->col,
                      "isInstance expects a class name as the second argument");
            }
            e.ownerClass = typeFq; // stash resolved class for codegen
            return TypeRef::prim(TypeRef::Kind::Bool);
        }
        if (name->name == "str") {
            e.kind = CallKind::Builtin;
            e.targetName = "str";
            if (e.args.size() != 1) {
                error(e.line, e.col, "str expects exactly 1 argument");
            } else {
                TypeRef t = checkExpr(*e.args[0]);
                bool ok = isDisplayable(t) || t.isBinary();
                if (!t.isError() && !ok)
                    error(e.args[0]->line, e.args[0]->col,
                          "str cannot convert a value of type " + typeRefName(t));
            }
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "input") {
            e.kind = CallKind::Builtin;
            e.targetName = "input";
            if (!e.args.empty())
                error(e.line, e.col, "input expects no arguments");
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (name->name == "argc") {
            e.kind = CallKind::Builtin;
            e.targetName = "argc";
            if (!e.args.empty())
                error(e.line, e.col, "argc expects no arguments");
            return TypeRef::prim(TypeRef::Kind::Int);
        }
        if (name->name == "free") {
            // Frees a heap object created with `new` (or a pointer). Use with care.
            e.kind = CallKind::Builtin;
            e.targetName = "free";
            if (e.args.size() != 1) {
                error(e.line, e.col, "free expects exactly 1 argument");
            } else {
                TypeRef t = checkExpr(*e.args[0]);
                bool ok = t.isPointer() || t.isFunction() || t.isFuture() ||
                          (t.isNamed() && reg_->isClass(t.name));
                if (!t.isError() && !ok)
                    error(e.args[0]->line, e.args[0]->col,
                          "free expects a class instance or pointer, got " + typeRefName(t));
            }
            return TypeRef::prim(TypeRef::Kind::Void);
        }
        if (name->name == "argv") {
            e.kind = CallKind::Builtin;
            e.targetName = "argv";
            if (e.args.size() != 1) {
                error(e.line, e.col, "argv expects exactly 1 argument (an index)");
            } else {
                TypeRef t = checkExpr(*e.args[0]);
                if (!t.isError() && t.kind != TypeRef::Kind::Int)
                    error(e.args[0]->line, e.args[0]->col,
                          "argv expects an int index, got " + typeRefName(t));
            }
            return TypeRef::prim(TypeRef::Kind::String);
        }
        if (auto t = checkTypeNameCast(e, *name)) return *t;
        std::string fnFq = reg_->resolveFunc(name->name, currentNs_);
        // A generic function called without (or with `auto`) type arguments.
        if (fnFq.empty() && program_)
            for (const auto &cand : nameCandidates(name->name, currentNs_, program_->uses))
                if (program_->generics.functions.count(cand))
                    return *tryInferCall(e, name->name, program_->generics.functions.at(cand), expCall);
        if (fnFq.empty()) {
            error(e.line, e.col, "unknown function '" + name->name + "'");
            for (auto &a : e.args) checkExpr(*a);
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        return resolveFreeCall(e, fnFq);
    }

    auto *mem = as<MemberExpr>(e.callee.get());
    if (!mem) {
        // Any other expression producing a function value: `make()(x)`, `fs[i](x)`.
        TypeRef ft = checkExpr(*e.callee);
        if (ft.isFunction()) return checkFnValueCall(e, ft);
        if (!ft.isError()) error(e.line, e.col, "this expression is not callable");
        for (auto &a : e.args) checkExpr(*a);
        return TypeRef::prim(TypeRef::Kind::Error);
    }

    // Static method or namespace-qualified function: a pure name chain whose
    // head is not a local variable.
    auto chain = flattenNames(e.callee.get());
    if (chain && chain->size() >= 2 && lookupLocal((*chain)[0]) == nullptr) {
        std::string last = chain->back();
        std::string prefix = joinDots(*chain, chain->size() - 1);
        std::string clsFq = reg_->resolveType(prefix, currentNs_);
        if (!clsFq.empty() && reg_->isClass(clsFq)) {
            std::vector<const MethodInfo *> statics;
            const MethodInfo *anyMi = nullptr;
            for (const MethodInfo *c : reg_->findMethodsBySource(clsFq, last)) {
                anyMi = c;
                if (c->isStatic) statics.push_back(c);
            }
            if (!statics.empty()) {
                const MethodInfo *mi = resolveMethodOverload(
                    statics, e.args, e.line, e.col, "static method '" + clsFq + "." + last + "'", nullptr,
                    e.spreadLast);
                if (!mi) return TypeRef::prim(TypeRef::Kind::Error);
                mem->kind = MemberKind::StaticTarget;
                mem->qualified = clsFq;
                e.kind = CallKind::StaticMethod;
                e.targetName = clsFq;
                e.methodName = mi->name;
                e.ownerClass = mi->definingClass;
                if (!checkAccess(mi->access, mi->definingClass))
                    error(e.line, e.col, (propertyOf(last).empty() ? "static method '" : "static property accessor '") +
                                             memberDisplayName(last) + "' is " + accessName(mi->access));
                return mi->returnType;
            }
            const MethodInfo *mi = anyMi;
            if (mi && !mi->isStatic) {
                error(e.line, e.col, "method '" + last + "' is not static; call it on an instance");
                return TypeRef::prim(TypeRef::Kind::Error);
            }
        }
        std::string fnFq = reg_->resolveFunc(joinDots(*chain, chain->size()), currentNs_);
        if (!fnFq.empty()) {
            return resolveFreeCall(e, fnFq);
        }
        // A static generic method called without type arguments.
        if (!clsFq.empty() && program_) {
            auto gm = program_->generics.methods.find(clsFq + "." + last);
            if (gm != program_->generics.methods.end())
                return *tryInferCall(e, last, gm->second, expCall);
        }
        // `Cache.items.size()`, `config.limits.get()`: the prefix is a value (a
        // static field or a global, maybe followed by fields), so this is a
        // method call on it, checked below like any other.
        bool onValue = clsFq.empty() && !reg_->resolveGlobal((*chain)[0], currentNs_).empty();
        std::string noField, noFieldName;               // `Class.missing.m()`: the class and the name it lacks
        for (size_t k = 1; !onValue && clsFq.empty() && k + 1 < chain->size(); ++k) {
            std::string owner = joinDots(*chain, k);
            std::string ofq = reg_->resolveType(owner, currentNs_);
            if (!ofq.empty() && reg_->isClass(ofq)) {
                onValue = reg_->global(ofq + "." + (*chain)[k]) != nullptr;
                if (!onValue) { noField = ofq; noFieldName = (*chain)[k]; }
            } else if (ofq.empty()) {
                onValue = !reg_->resolveGlobal(joinDots(*chain, k + 1), currentNs_).empty();
            }
            if (!ofq.empty()) break;
        }
        if (!onValue) {
            if (!noField.empty())
                error(e.line, e.col, "class '" + noField + "' has no static field '" + noFieldName + "'");
            else
                error(e.line, e.col, "unknown function or static method '" +
                                         joinDots(*chain, chain->size()) + "'");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
    }

    // Instance method: dispatch on the object's class via its vtable.
    TypeRef objType = checkExpr(*mem->object);
    if (objType.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    // `xs.size()` and `xs.isEmpty()` on a variadic parameter, as on an Array.
    if (objType.isSlice() && e.args.empty() && (mem->member == "size" || mem->member == "isEmpty")) {
        bool empty = mem->member == "isEmpty";
        e.kind = CallKind::Builtin;
        e.targetName = empty ? "__restEmpty" : "__restSize";
        return TypeRef::prim(empty ? TypeRef::Kind::Bool : TypeRef::Kind::Int);
    }
    // `n.toHex()` on a built-in value: the static method of its type's class in
    // std.types, with the value first (`Integer.toHex(n)`): one plain call.
    if (std::vector<std::string> owners = valueMethodClasses(objType); !owners.empty()) {
        for (const auto &owner : owners) {
            bool has = program_ && program_->generics.methods.count(owner + "." + mem->member);   // (`Null.orElse<T>`)
            for (const MethodInfo *m : reg_->findMethodsBySource(owner, mem->member))
                if (m->isStatic && !m->paramTypes.empty()) has = true;
            if (!has) continue;
            auto cls = std::make_unique<NameExpr>();
            cls->name = owner;
            cls->line = mem->line;
            cls->col = mem->col;
            e.args.insert(e.args.begin(), std::move(mem->object));
            mem->object = std::move(cls);
            return checkCall(e);
        }
        if (useExtension(e, *mem, objType)) return checkCall(e);
        std::string kind = typeRefName(objType);
        std::string a = std::string("aeiou").find(kind[0]) != std::string::npos ? "an " : "a ";
        std::string where = owners.back().substr(owners.back().rfind('.') + 1);
        error(mem->line, mem->col, reg_->isClass(owners.back())
                                       ? a + kind + " has no method '" + mem->member + "' (see " + where + " in std/types)"
                                       : a + kind + " has no methods without std/types: import \"std\" (or \"std/types\")");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    // `obj.handler(x)` where `handler` is a field holding a function value.
    if (objType.isNamed() && (reg_->isClass(objType.name) || reg_->isStruct(objType.name))) {
        const FieldInfo *fld = reg_->isClass(objType.name)
                                   ? reg_->findField(objType.name, mem->member)
                                   : reg_->findStructField(objType.name, mem->member);
        if (fld && fld->type.isFunction() &&
            (!reg_->isClass(objType.name) ||
             reg_->findMethodsBySource(objType.name, mem->member).empty())) {
            TypeRef ft = checkExpr(*e.callee);
            return checkFnValueCall(e, ft);
        }
    }

    // `p.m(args)` on a struct: its method is the function `S__m(self: S*, args)`.
    if (objType.isNamed() && reg_->isStruct(objType.name)) {
        const StructInfo *si = reg_->strct(objType.name);
        auto it = si && si->decl ? si->decl->methodFns.find(mem->member) : std::map<std::string, std::string>::iterator();
        if (si && si->decl && it != si->decl->methodFns.end()) {
            auto *ix = as<IndexExpr>(mem->object.get());
            if (!isLvalue(*mem->object) || (ix && !ix->overloadClass.empty())) {
                error(mem->line, mem->col, "call '" + mem->member + "' on a struct variable or field "
                                           "(the method may change it): `let v = ...` then `v." + mem->member + "()`");
                return TypeRef::prim(TypeRef::Kind::Error);
            }
            auto addr = std::make_unique<AddrOfExpr>();
            addr->line = mem->object->line;
            addr->col = mem->object->col;
            addr->operand = std::move(mem->object);
            auto callee = std::make_unique<NameExpr>();
            callee->name = it->second;
            callee->line = mem->line;
            callee->col = mem->col;
            e.callee = std::move(callee);
            e.args.insert(e.args.begin(), std::move(addr));
            return resolveFreeCall(e, it->second);
        }
        if (useExtension(e, *mem, objType)) return checkCall(e);
        error(mem->line, mem->col, "struct '" + prettyNames(objType.name) + "' has no method '" + mem->member + "'");
        return TypeRef::prim(TypeRef::Kind::Error);
    }

    // Interface-typed receiver: dispatch through the interface's itable.
    if (objType.isNamed() && reg_->isInterface(objType.name)) {
        std::vector<const MethodInfo *> declared = reg_->findInterfaceMethods(objType.name, mem->member);
        const MethodInfo *mi = declared.empty() ? nullptr : declared[0];
        if (!mi && program_) {
            // A generic method of the interface called without type arguments: they are
            // inferred, and the next pass calls (and makes) the instance `m$Args`.
            auto gm = program_->generics.methods.find(objType.name + "." + mem->member);
            if (gm != program_->generics.methods.end())
                return *tryInferCall(e, mem->member, gm->second, expCall);
        }
        if (!mi && program_) {
            auto bf = program_->generics.boundFailures.find(objType.name + "." + mem->member);
            if (bf != program_->generics.boundFailures.end()) {
                error(mem->line, mem->col, bf->second);
                return TypeRef::prim(TypeRef::Kind::Error);
            }
        }
        if (!mi) {
            if (useExtension(e, *mem, objType)) return checkCall(e);
            error(mem->line, mem->col, "interface '" + objType.name +
                                           "' has no method '" + mem->member + "'");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        mem->kind = MemberKind::MethodRef;
        e.kind = CallKind::InstanceMethod;
        e.ifaceDispatch = true;
        e.ownerClass = objType.name; // interface fq
        mi = resolveMethodOverload(declared, e.args, e.line, e.col, "method '" + objType.name + "." + mem->member + "'",
                                   nullptr, e.spreadLast);
        if (!mi) return TypeRef::prim(TypeRef::Kind::Error);
        e.methodName = mi->name;
        if (mi->returnType.isNamed() && mi->returnType.name == "Self") {
            error(mem->line, mem->col, "method '" + mem->member + "' returns Self, which cannot be called through "
                                       "interface '" + objType.name + "' yet: call it on a class value");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        return mi->returnType;
    }

    if (!objType.isNamed() || !reg_->isClass(objType.name)) {
        if (useExtension(e, *mem, objType)) return checkCall(e);
        error(mem->line, mem->col, "cannot call method '" + mem->member +
                                       "' on a value of type " + typeRefName(objType) + maybeNullHint(objType));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    std::vector<const MethodInfo *> cands;
    for (const MethodInfo *c : reg_->findMethodsBySource(objType.name, mem->member))
        if (!c->isStatic) cands.push_back(c);
    // A generic method called without type arguments (on this class or a base).
    if (cands.empty() && program_) {
        std::string cur = objType.name;
        for (int guard = 0; !cur.empty() && guard < 100; ++guard) {
            auto gm = program_->generics.methods.find(cur + "." + mem->member);
            if (gm != program_->generics.methods.end())
                return *tryInferCall(e, mem->member, gm->second, expCall);
            const ClassInfo *ci = reg_->cls(cur);
            cur = ci ? ci->baseClass : "";
        }
    }
    if (cands.empty() && program_) {
        auto bf = program_->generics.boundFailures.find(objType.name + "." + mem->member);
        if (bf != program_->generics.boundFailures.end()) {
            error(mem->line, mem->col, bf->second);
            for (auto &a : e.args) checkExpr(*a);
            return TypeRef::prim(TypeRef::Kind::Error);
        }
    }
    if (cands.empty() && useExtension(e, *mem, objType)) return checkCall(e);
    if (cands.empty() && reg_->isClass(objType.name)) {
        // A name the class lacks: Object's (std.types), with the object first (`u.toMap()`).
        bool has = false;
        for (const MethodInfo *m : reg_->findMethodsBySource("std.types.Object", mem->member))
            if (m->isStatic && !m->paramTypes.empty()) has = true;
        if (has) {
            auto cls = std::make_unique<NameExpr>();
            cls->name = "std.types.Object";
            cls->line = mem->line;
            cls->col = mem->col;
            e.args.insert(e.args.begin(), std::move(mem->object));
            mem->object = std::move(cls);
            return checkCall(e);
        }
    }
    if (cands.empty()) {
        std::string why, key = objType.name + "." + mem->member;
        if (program_ && program_->generics.tooDeep.count(key)) why = " (it would make the class nest itself more than 3 deep)";
        // (one left out until a call needs it: made on the next pass)
        if (program_ && infer_ && program_->generics.deferred.count(key) && infer_->methods.insert(key).second) infer_->added++;
        error(mem->line, mem->col, "type '" + objType.name + "' has no method '" +
                                       mem->member + "'" + why);
        for (auto &a : e.args) checkExpr(*a);
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    const MethodInfo *mi = resolveMethodOverload(cands, e.args, e.line, e.col,
                                                 "method '" + objType.name + "." + mem->member + "'", nullptr, e.spreadLast);
    if (!mi) return TypeRef::prim(TypeRef::Kind::Error);
    if (!checkAccess(mi->access, mi->definingClass))
        error(mem->line, mem->col, (propertyOf(mem->member).empty() ? "method '" : "property accessor '") +
                                       memberDisplayName(mem->member) + "' is " +
                                       accessName(mi->access) + " in '" +
                                       mi->definingClass + "'");

    // Find the vtable slot owner for the static receiver type.
    std::string slotOwner = objType.name;
    if (const ClassInfo *ci = reg_->cls(objType.name)) {
        for (const auto &s : ci->slots)
            if (s.name == mi->name) { slotOwner = s.slotOwner; break; }
    }
    mem->kind = MemberKind::MethodRef;
    mem->ownerClass = objType.name;
    e.kind = CallKind::InstanceMethod;
    e.methodName = mi->name;
    e.ownerClass = objType.name;
    e.slotOwner = slotOwner;
    // `-> Self`: the receiver's own class (its static type here).
    TypeRef result = mi->returnType;
    if (mi->returnsSelf) result = mi->returnType.isNullable() ? TypeRef::nullable(objType) : objType;
    if (mem->optional) checkOptionalResult(e.line, e.col, result, /*allowVoid=*/true);
    return result;
}

void TypeChecker::checkOptionalResult(int line, int col, const TypeRef &t,
                                     bool allowVoid) {
    if (t.isError()) return;
    if (allowVoid && t.isVoid()) return;
    bool bad = t.isVoid() ||
               (t.isNamed() && (reg_->isStruct(t.name) || reg_->isInterface(t.name)));
    if (bad)
        error(line, col, "optional chaining '?.' cannot yield " + typeRefName(t) +
                             " (a value-type or interface); use '.' instead");
}

// `Class.field` where `field` is a static field — resolved like an enum value
// (a name chain whose head is not a local).
std::optional<TypeRef> TypeChecker::tryStaticField(MemberExpr &e) {
    auto chain = flattenNames(&e);
    if (!chain || chain->size() < 2) return std::nullopt;
    if (lookupLocal((*chain)[0]) != nullptr) return std::nullopt;
    std::string member = chain->back();
    std::string prefix = joinDots(*chain, chain->size() - 1);
    std::string clsFq = reg_->resolveType(prefix, currentNs_);
    if (clsFq.empty() || !reg_->isClass(clsFq)) return std::nullopt;
    const GlobalInfo *gi = reg_->findStaticField(clsFq, member);
    if (!gi) return std::nullopt;
    if (!checkAccess(gi->access, gi->ownerClass))
        error(e.line, e.col, "static field '" + member + "' is " +
                                 accessName(gi->access) + " in '" + gi->ownerClass + "'");
    e.kind = MemberKind::StaticField;
    e.qualified = gi->cName;
    return gi->type;
}

// A function value has no place for a variadic call's argument count.
static std::string variadicValue(const std::string &what) {
    return what + " has a variadic parameter, so it cannot be used as a value: call it, or wrap the call in a lambda";
}

// `obj.method` as a value: `fn(a, b) => obj.method(a, b)`. The object is read
// when the function is called, so it must be a variable, `self`, or fields of
// those. An overloaded method needs the expected function type to pick one.
TypeRef TypeChecker::bindMethod(MemberExpr &e, const TypeRef &objType, const TypeRef *want) {
    std::function<bool(const Expr *)> pure = [&](const Expr *x) {
        if (as<const NameExpr>(x) || as<const SelfExpr>(x) || as<const SuperExpr>(x)) return true;
        if (auto *m = as<const MemberExpr>(x)) return pure(m->object.get());
        return false;
    };
    if (!pure(e.object.get())) {
        error(e.line, e.col, "to use '" + e.member + "' as a value, put the object in a variable first");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    std::vector<const MethodInfo *> cands;
    for (const MethodInfo *m : reg_->findMethodsBySource(objType.name, e.member))
        if (!m->isStatic) cands.push_back(m);
    const MethodInfo *mi = cands.size() == 1 ? cands[0] : nullptr;
    if (!mi && want && want->isFunction())
        for (const MethodInfo *m : cands)
            if (m->paramTypes == want->fnParams) mi = m;
    if (!mi) {
        error(e.line, e.col, "method '" + e.member + "' is overloaded; give the variable a function type to pick one");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (mi->isVariadic) {
        error(e.line, e.col, variadicValue("method '" + mi->definingClass + "." + e.member + "'"));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    auto lam = std::make_unique<LambdaExpr>();
    lam->line = e.line;
    lam->col = e.col;
    lam->isArrow = true;
    auto call = std::make_unique<CallExpr>();
    call->line = e.line;
    call->col = e.col;
    auto callee = std::make_unique<MemberExpr>();
    callee->line = e.line;
    callee->col = e.col;
    callee->object = cloneExpression(e.object.get());
    callee->member = e.member;
    call->callee = std::move(callee);
    for (size_t i = 0; i < mi->paramTypes.size(); ++i) {
        Param p;
        p.name = "arg__" + std::to_string(i);
        p.type = mi->paramTypes[i];
        lam->params.push_back(p);
        lam->paramTyped.push_back(true);
        auto n = std::make_unique<NameExpr>();
        n->name = p.name;
        n->line = e.line;
        n->col = e.col;
        call->args.push_back(std::move(n));
    }
    lam->exprBody = std::move(call);
    e.bound = std::move(lam);
    return checkExpr(*e.bound);
}

// The classes in std.types whose static methods a built-in value of type `t`
// takes as methods, the most specific first (a byte's are Byte's, then
// Integer's; a `T?`'s are Null's; an `any`'s Object's); none for other types
// (an object takes Object's only for names its class lacks).
std::vector<std::string> TypeChecker::valueMethodClasses(const TypeRef &t) const {
    switch (t.kind) {
        case TypeRef::Kind::Int:
            if (t.bits == 8 && t.isUnsigned) return {"std.types.Byte", "std.types.Integer"};
            return {"std.types.Integer"};
        case TypeRef::Kind::Float: return {"std.types.Float"};
        case TypeRef::Kind::String: return {"std.types.String"};
        case TypeRef::Kind::Bool: return {"std.types.Bool"};
        case TypeRef::Kind::Nullable: return {"std.types.Null"};
        case TypeRef::Kind::Any: return {"std.types.Object"};
        default: return {};
    }
}

// Inside lambdas, `self` (used directly or through `super`) is captured like
// any other outer variable.
void TypeChecker::captureSelf() {
    TypeRef t = TypeRef::named(currentClass_);
    for (auto &ctx : lambdaStack_) {
        bool have = false;
        for (const auto &c : ctx.lam->captures) if (c.name == "self") have = true;
        if (!have) ctx.lam->captures.push_back({"self", t});
    }
}

TypeRef TypeChecker::checkMember(MemberExpr &e) {
    const TypeRef *expMember = expected_; // a function type picks an overloaded method value
    expected_ = nullptr;
    // `EnumType.Member` is a constant, not a field access on a value.
    if (auto enumTy = tryEnumValue(e)) return *enumTy;
    if (auto sf = tryStaticField(e)) return *sf;
    if (auto sp = tryPropertyRead(e, nullptr)) return *sp; // `Class.name` through a static getter
    // `Integer.compare` as a value: `fn(a, b) => Integer.compare(a, b)` (of overloads,
    // the one the expected function type takes).
    if (auto chain = flattenNames(&e); chain && chain->size() >= 2 && lookupLocal((*chain)[0]) == nullptr) {
        std::string clsFq = reg_->resolveType(joinDots(*chain, chain->size() - 1), currentNs_);
        if (!clsFq.empty() && reg_->isClass(clsFq)) {
            std::vector<const MethodInfo *> cands;
            for (const MethodInfo *m : reg_->findMethodsBySource(clsFq, e.member))
                if (m->isStatic) cands.push_back(m);
            if (!cands.empty()) {
                const MethodInfo *mi = cands.size() == 1 ? cands[0] : nullptr;
                if (!mi && expMember && expMember->isFunction())
                    for (const MethodInfo *m : cands)
                        if (m->paramTypes == expMember->fnParams) mi = m;
                if (!mi) {
                    error(e.line, e.col, "static method '" + e.member + "' is overloaded; give the variable a function type to pick one");
                    return TypeRef::prim(TypeRef::Kind::Error);
                }
                if (mi->isVariadic) {
                    error(e.line, e.col, variadicValue("static method '" + clsFq + "." + e.member + "'"));
                    return TypeRef::prim(TypeRef::Kind::Error);
                }
                auto lam = std::make_unique<LambdaExpr>();
                lam->line = e.line;
                lam->col = e.col;
                lam->isArrow = true;
                auto call = std::make_unique<CallExpr>();
                call->line = e.line;
                call->col = e.col;
                auto callee = std::make_unique<MemberExpr>();
                callee->line = e.line;
                callee->col = e.col;
                auto owner = std::make_unique<NameExpr>();
                owner->name = clsFq;
                owner->line = e.line;
                owner->col = e.col;
                callee->object = std::move(owner);
                callee->member = e.member;
                call->callee = std::move(callee);
                for (size_t i = 0; i < mi->paramTypes.size(); ++i) {
                    Param p;
                    p.name = "arg__" + std::to_string(i);
                    p.type = mi->paramTypes[i];
                    lam->params.push_back(p);
                    lam->paramTyped.push_back(true);
                    auto n = std::make_unique<NameExpr>();
                    n->name = p.name;
                    n->line = e.line;
                    n->col = e.col;
                    call->args.push_back(std::move(n));
                }
                lam->exprBody = std::move(call);
                e.bound = std::move(lam);
                return checkExpr(*e.bound);
            }
        }
    }
    // `super.count` for a static field: the parent's (or an ancestor's).
    if (as<SuperExpr>(e.object.get()))
        if (const ClassInfo *ci = currentClass_.empty() ? nullptr : reg_->cls(currentClass_); ci && !ci->baseClass.empty())
            if (const GlobalInfo *gi = reg_->findStaticField(ci->baseClass, e.member)) {
                if (!checkAccess(gi->access, gi->ownerClass))
                    error(e.line, e.col, "static field '" + e.member + "' is " + accessName(gi->access) + " in '" + gi->ownerClass + "'");
                e.kind = MemberKind::StaticField;
                e.qualified = gi->cName;
                return gi->type;
            }
    TypeRef objType = checkExpr(*e.object);
    if (objType.isError()) return TypeRef::prim(TypeRef::Kind::Error);
    // `arr.length` is the fixed length of an array, as an int.
    if (objType.isArray()) {
        if (e.member == "length") return TypeRef::prim(TypeRef::Kind::Int);
        error(e.line, e.col,
              objType.isSlice() ? "a variadic parameter has no member '" + e.member + "' (only 'length', size() and isEmpty())"
                                : "an array has no member '" + e.member + "' (only 'length')");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    // `s.length` is a string's length in bytes (UTF-8), as an int.
    if (objType.kind == TypeRef::Kind::String) {
        if (e.member == "length") return TypeRef::prim(TypeRef::Kind::Int);
        error(e.line, e.col, "a string has no member '" + e.member + "' (only 'length'; see Str for the rest)");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    // `bytes.length` is the runtime byte count of a binary value, as an int.
    if (objType.isBinary()) {
        if (e.member == "length") return TypeRef::prim(TypeRef::Kind::Int);
        error(e.line, e.col,
              "a binary value has no member '" + e.member + "' (only 'length')");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (objType.isNamed() && reg_->isStruct(objType.name)) {
        const FieldInfo *f = reg_->findStructField(objType.name, e.member);
        if (!f) {
            error(e.line, e.col, "struct '" + objType.name + "' has no field '" +
                                     e.member + "'");
            return TypeRef::prim(TypeRef::Kind::Error);
        }
        e.kind = MemberKind::InstanceField;
        e.ownerClass = objType.name;
        return f->type;
    }
    if (objType.isNamed() && reg_->isInterface(objType.name))
        if (auto p = tryPropertyRead(e, &objType)) return *p;
    if (!objType.isNamed() || !reg_->isClass(objType.name)) {
        error(e.line, e.col, "cannot access member '" + e.member +
                                 "' of a value of type " + typeRefName(objType) + maybeNullHint(objType));
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    const FieldInfo *f = reg_->findField(objType.name, e.member);
    if (!f) {
        if (auto p = tryPropertyRead(e, &objType)) return *p;
        if (reg_->findMethod(objType.name, e.member))
            return bindMethod(e, objType, expMember);
        else
            error(e.line, e.col, "type '" + objType.name + "' has no field '" +
                                     e.member + "'");
        return TypeRef::prim(TypeRef::Kind::Error);
    }
    if (!checkAccess(f->access, f->definingClass))
        error(e.line, e.col, "field '" + e.member + "' is " +
                                 accessName(f->access) + " in '" + f->definingClass + "'");
    e.kind = MemberKind::InstanceField;
    e.ownerClass = f->definingClass;
    if (e.optional) checkOptionalResult(e.line, e.col, f->type, /*allowVoid=*/false);
    return f->type;
}

} // namespace grav
