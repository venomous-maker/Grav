#ifndef GRAV_SEMA_TYPECHECKER_H
#define GRAV_SEMA_TYPECHECKER_H

#include <map>
#include <set>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "ast/ast.h"
#include "common/diagnostics.h"
#include "sema/symbols.h"

namespace grav {

// Type-checks statement/expression bodies against a built Registry, enforcing
// strong typing, access control and readonly rules, and annotating the AST with
// resolved types and call/member resolutions for the code generator.
// Implemented across typechecker.cpp (driver + statements) and
// typechecker_expr.cpp (expressions).
// Type arguments inferred for generic calls (`maxOf(1, 2)`, `new Box(5)`,
// `new Array<auto>()`), keyed by call site. The driver re-runs the front end with
// them filled in as explicit `::<...>` arguments.
struct InferenceTable {
    std::map<std::string, std::vector<TypeRef>> entries; // "line:col:name" -> source-form args
    // "Instance.method": methods left out of a generic class's instance (each would
    // make a deeper instance of the class: Coll<T>.chunk() -> Coll<Coll<T>>) that a
    // call needs, made on the next pass.
    std::set<std::string> methods;
    // "Instance.method": every method of a generic instance a call resolved to (kept
    // with what the C uses, for the next build's LazyPlan; not saved here).
    std::set<std::string> called;
    int added = 0;                                       // new entries in the latest pass
};
// Fills recorded inferences into a freshly parsed program as explicit type arguments.
void applyInferences(Program &program, const InferenceTable &table);
// Whether an expression's type is decided by where it is used (`new Pair(a, b)`, `[...]`).
bool takesTypeFromContext(const Expr &e);
// The key of an inferred call: its declaration (`Box$int`; "" outside one), position and name.
std::string siteKey(const std::string &scope, int line, int col, const std::string &name);

// "(key: long) -> bool" and "method 'A.m'" -> "method 'A.m(key: long) -> bool'".
std::string signatureText(const std::vector<std::string> &names, const std::vector<TypeRef> &types,
                          const TypeRef &ret, bool variadic);
std::string withSignature(const std::string &what, const std::string &sig);

class TypeChecker {
public:
    void setInference(InferenceTable *table) { infer_ = table; }
    const std::vector<GravError> &check(Program &program, const Registry &reg);
    const std::vector<GravError> &errors() const { return errors_; }
    // Every local binding the checker declared (let, for-in, catch, lambda and
    // function parameters, match bindings) with its type, for `grav check --types`.
    struct Binding {
        std::string name;
        TypeRef type;
        int line = 0, col = 0; // in the combined source
    };
    void recordBindings(bool on) { recordBindings_ = on; }
    const std::vector<Binding> &bindings() const { return bindings_; }
    // A callee's parameter names and defaults (named arguments and defaults).
    struct ParamList;
    static bool hasNamedArg(const std::vector<ExprPtr> &args) {
        for (const auto &a : args)
            if (as<const NamedArgExpr>(a.get())) return true;
        return false;
    }
    void narrowByType(const std::vector<ExprPtr> &args, const std::vector<ParamList> &cands,
                      std::vector<size_t> &fitting);
    struct ParamList {
        std::vector<std::string> names;
        std::vector<std::shared_ptr<Expr>> defaults;
        bool variadic = false;
        std::string ns;
    };
    // For the completeArgs call being made: each candidate's resolved parameter types,
    // when the call names an argument (several overloads that take it by name and
    // count are then chosen by type). Null otherwise.
    const std::vector<const std::vector<TypeRef> *> *candTypes_ = nullptr;

private:
    // driver (typechecker.cpp)
    void checkFunction(FunctionDecl &fn);
    void checkClass(ClassDecl &cls);
    void checkBlock(Block &block);
    void checkStmt(Stmt &stmt);
    void checkGlobal(GlobalVarDecl &g);
    void checkStaticFields(ClassDecl &cls);
    // Resolves `Class.field` to a static field if it is one; returns its type, or
    // nullopt to fall through to ordinary member handling.
    std::optional<TypeRef> tryStaticField(MemberExpr &e);
    void checkLet(LetStmt &s);
    void checkAssign(AssignStmt &s);
    // Validates the operator of a compound assignment (`x += y`) against the
    // resolved target/value types.
    void checkCompound(const AssignStmt &s, const TypeRef &targetType,
                       const TypeRef &valueType);
    void checkReturn(ReturnStmt &s);
    void checkIf(IfStmt &s);
    void checkWhile(WhileStmt &s);
    void checkDoWhile(DoWhileStmt &s);
    void checkFor(ForStmt &s);
    void checkSwitch(SwitchStmt &s);
    void checkForIn(ForInStmt &s);
    void checkThrow(ThrowStmt &s);
    void checkTry(TryStmt &s);
    void checkDefer(DeferStmt &s);
    void requireBool(Expr &cond, const char *ctx);
    // Errors when a non-void body can fall off its end without returning.
    void checkFallthrough(const Block &body, const TypeRef &ret, int line, int col,
                          const std::string &what);

    // typechecker_infer.cpp — inferring omitted / `auto` generic type arguments.
    using Subst = std::map<std::string, TypeRef>;
    std::optional<TypeRef> tryInferCall(CallExpr &e, const std::string &name,
                                        const std::vector<GenericSig> &sigs, const TypeRef *expected);
    std::optional<TypeRef> tryInferNew(NewExpr &e, const TypeRef *expected);
    // Unifies the signature with the arguments (and expected result); binds `out`.
    bool inferArgs(const GenericSig &sig, std::vector<ExprPtr> &args,
                   const std::vector<TypeRef> &explicitArgs, const TypeRef *expected, Subst &out,
                   std::string &why, bool spread = false);
    void unify(const TypeRef &param, const TypeRef &arg, const std::vector<std::string> &tps,
               Subst &s) const;
    TypeRef substitute(const TypeRef &t, const Subst &s) const;
    bool mentions(const TypeRef &t, const std::vector<std::string> &tps, const Subst &s) const;
    TypeRef toSource(const TypeRef &t) const;     // instance names -> Template<args>
    TypeRef toCanonical(const TypeRef &t) const;  // Template<args> -> existing instance name
    std::optional<TypeRef> recordInference(int line, int col, const std::string &name,
                                           const std::vector<std::string> &tps, const Subst &s,
                                           const TypeRef &ret);
    Program *program_ = nullptr;
    InferenceTable *infer_ = nullptr;

    // typechecker_lambda.cpp — lambdas, captures, function values.
    TypeRef checkLambda(LambdaExpr &e);
    // checkExpr with an expected type, used to infer untyped lambda parameters.
    TypeRef checkExprExpect(Expr &e, const TypeRef &expected);
    // Records that local `name` (declared in scope `scopeIdx`) is used inside
    // the lambdas nested deeper than it; returns true if it was captured.
    bool noteCapture(const std::string &name, const TypeRef &type, size_t scopeIdx);
    // Is local `name` captured by the innermost lambda (so it may not be assigned)?
    bool isCapturedHere(const std::string &name);
    bool useExtension(CallExpr &e, MemberExpr &mem, const TypeRef &objType);
    // A free function named in value position: its type as a function value.
    std::optional<TypeRef> tryFunctionRef(NameExpr &e);
    // `f(args)` where f evaluates to a function value.
    TypeRef checkFnValueCall(CallExpr &e, const TypeRef &fnType);

    // typechecker_ops.cpp — operator overloading, element loops, printing.
    // Picks among same-named method overloads for a call and checks the
    // arguments: an exact match of the call's arity first, then a unique
    // assignable one, then (the same two ways) one whose left-out trailing
    // parameters all have defaults. Reports and returns null when nothing
    // matches. `cands` must already be filtered to static/instance; `pls`, when
    // given, are their parameter lists (names and defaults: constructors).
    // `spread`: the last argument is `...xs`.
    const MethodInfo *resolveMethodOverload(const std::vector<const MethodInfo *> &cands,
                                            std::vector<ExprPtr> &args, int line, int col,
                                            const std::string &what,
                                            const std::vector<ParamList> *pls = nullptr,
                                            bool spread = false);
    const MethodInfo *chooseMethodOverload(const std::vector<const MethodInfo *> &cands,
                                           std::vector<ExprPtr> &args, int line, int col,
                                           const std::string &what,
                                           const std::vector<ParamList> *pls, bool spread);
    // `f(a, ...xs)`: the index of the variadic signature that takes these arguments
    // (`sigs`: each candidate's parameter types, null for one without a variadic
    // parameter), or -1 after reporting an error. `what` names the callee.
    int resolveSpread(const std::vector<const std::vector<TypeRef> *> &sigs, std::vector<ExprPtr> &args,
                      int line, int col, const std::string &what);
    bool holdsRefs(const TypeRef &t) const;
    // Declares a function's, method's or constructor's parameters as locals.
    void declareParams(const std::vector<Param> &params, int line, int col);
    // Chooses a constructor overload of `classFq` for `args` (checks them); returns
    // its index, or -1 after reporting an error.
    int resolveCtor(const std::string &classFq, std::vector<ExprPtr> &args, int line, int col,
                    const std::string &what, bool spread = false);
    // Overload choice for a single right-hand operand / index (no expressions).
    const MethodInfo *pickByOperand(const std::vector<const MethodInfo *> &cands,
                                    const TypeRef &operand) const;
    // A class operator method (`fn operator+`) implementing `e`, if any.
    std::optional<TypeRef> tryOperatorOverload(BinaryExpr &e, const TypeRef &lt,
                                               const TypeRef &rt);
    // `obj[i]` on a class with `operator[]`; nullopt when `base` is not such a class.
    std::optional<TypeRef> tryIndexOverload(IndexExpr &e, const TypeRef &base);
    // operator[] / operator[]= taking `keys` (plus the value, `extra` = 1): the
    // best match by parameter count and types, or null.
    const MethodInfo *pickIndexMethod(const std::vector<const MethodInfo *> &cands,
                                      const std::vector<TypeRef> &keys, size_t extra) const;
    std::vector<TypeRef> checkIndexKeys(IndexExpr &e);
    void checkIndexAssign(AssignStmt &s, IndexExpr &ix, const TypeRef &base);
    // `xs[i].f = v` through operator[]: write the element copy back (true when rewritten).
    bool rewriteElementStore(AssignStmt &s);
    // Properties (typechecker_props.cpp): reads through `get name()`, writes
    // through `set name(v)`.
    std::string staticPropertyOwner(MemberExpr &e, bool getter);
    bool hasAccessor(const std::string &type, const std::string &method) const;
    std::optional<TypeRef> tryPropertyRead(MemberExpr &e, const TypeRef *objType);
    bool tryPropertyWrite(AssignStmt &s, MemberExpr &mem, bool blockLevel);
    bool isPropertyTarget(MemberExpr &mem);
    bool assignAtBlockLevel_ = false; // the assignment being checked is a statement of a block
    bool stmtAtBlockLevel_ = false;   // set by checkBlock for the statement it checks next
    // Values print/str/interpolation can render: primitives, enums (member name),
    // and classes/interfaces with `toString() -> string`.
    bool isDisplayable(const TypeRef &t) const;

    // expressions (typechecker_expr.cpp)
    TypeRef checkExpr(Expr &expr);
    TypeRef checkBinary(BinaryExpr &e);
    TypeRef checkUnary(UnaryExpr &e);
    TypeRef checkTernary(TernaryExpr &e);
    TypeRef checkAs(AsExpr &e);
    TypeRef checkIs(IsExpr &e);
    TypeRef checkAwait(AwaitExpr &e);
    TypeRef checkAddrOf(AddrOfExpr &e);
    TypeRef checkDeref(DerefExpr &e);
    TypeRef checkCoalesce(CoalesceExpr &e);
    // Resolves a `Type.Member` reference to an enum constant, if it is one.
    // Returns the enum type on success, or nullopt to fall through to normal
    // member handling.
    std::optional<TypeRef> tryEnumValue(MemberExpr &e);
    TypeRef checkIncDec(IncDecExpr &e);
    TypeRef checkCast(CastExpr &e);
    TypeRef checkSizeof(SizeofExpr &e);
    TypeRef checkArrayLiteral(ArrayLiteralExpr &e);
    TypeRef checkIndex(IndexExpr &e);
    TypeRef checkNew(NewExpr &e);
    TypeRef checkStructLiteral(StructLiteralExpr &e);
    TypeRef checkCall(CallExpr &e);
    std::optional<TypeRef> checkSuperCall(CallExpr &e);
    TypeRef resolveFreeCall(CallExpr &e, const std::string &fnFq);
    // Choosing among overloads (functions, methods and constructors alike).
    struct CallCandidate {
        const std::vector<TypeRef> *params;
        bool variadic;
        bool takes; // it takes this many arguments (left-out ones have defaults)
        // The type argument `i` goes to (a variadic parameter takes the rest).
        const TypeRef &param(size_t i) const {
            return variadic && i >= params->size() ? params->back() : (*params)[i];
        }
    };
    // The candidate `argTypes` choose, or -1 (`tied`: several fit equally well).
    int rankCandidates(const std::vector<CallCandidate> &cands, const std::vector<TypeRef> &argTypes, bool &tied) const;
    // Whether an argument has a type of its own, or takes it from its parameter.
    enum class ArgShape { Own, List, Lambda };
    static ArgShape argShape(const Expr *a);
    const TypeRef *contextParam(Expr &arg, size_t i, const std::vector<CallCandidate> &cands, bool &several);
    int checkOverloadArgs(const std::vector<ExprPtr> &args, size_t count, const std::vector<CallCandidate> &cands,
                          std::vector<TypeRef> &types);
    int arrayDefault(const std::vector<CallCandidate> &cands, const std::vector<ParamList> &pls,
                     const std::vector<TypeRef> &argTypes) const;
    static bool isArrayClass(const TypeRef &t);
    static std::string argName(const TypeRef &t);
    TypeRef peekType(Expr &e);
    const MethodInfo *collectionAdder(const TypeRef &t) const;
    void warnNullList(const std::vector<CallCandidate> &cands, size_t chosen, const std::vector<ExprPtr> &args,
                      const std::vector<TypeRef> &argTypes, const std::string &what);
    std::string listHint(const std::vector<CallCandidate> &cands, const std::vector<ExprPtr> &args,
                         const std::vector<TypeRef> &argTypes) const;
    void validateArgTypes(const std::vector<ExprPtr> &args,
                          const std::vector<TypeRef> &argTypes,
                          const std::vector<TypeRef> &params, bool variadic,
                          int line, int col, const std::string &what);
    TypeRef checkMember(MemberExpr &e); // value position (field read)
    bool isLvalue(const Expr &e) const;
    // Named arguments and defaults (typechecker_args.cpp).
    static ParamList paramList(const std::vector<Param> &ps, const std::string &ns);
    static ParamList paramList(const GenericSig &sig);
    // Matches named arguments to parameters and fills in left-out defaults for
    // the one candidate the call fits (its index; -1 when nothing needed doing,
    // -2 after an error). `byType`: a positional call several candidates fit is
    // left as it is (-3), for the caller to choose by type and fillDefaults.
    int completeArgs(std::vector<ExprPtr> &args, const std::vector<ParamList> &cands, int line, int col,
                     const std::string &what, bool byType = false);
    // Appends `pl`'s defaults for the parameters after the positional `args`.
    static void fillDefaults(std::vector<ExprPtr> &args, const ParamList &pl, int line, int col);
    // Whether every parameter of `pl` from `given` on has a default.
    static bool defaultsFrom(const ParamList &pl, size_t given);
    TypeRef checkDefaultArg(DefaultArgExpr &e);
    void checkDefaults(const std::vector<Param> &params);
    static void unwrapDefaults(std::vector<ExprPtr> &args);
    void checkArgValues(std::vector<ExprPtr> &args);
    std::optional<TypeRef> commonBase(const TypeRef &a, const TypeRef &b) const;
    TypeRef checkSlice(IndexExpr &e, const TypeRef &base);
    TypeRef buildCollection(ArrayLiteralExpr &e, const TypeRef &type);
    TypeRef spreadElement(Expr &arg);
    TypeRef bindMethod(MemberExpr &e, const TypeRef &objType, const TypeRef *want);
    TypeRef inferReturnType(const std::vector<TypeRef> &types, int line, int col, const std::string &what);
    void unreachableDefault(SwitchStmt &s);
    bool lambdaMentions(LambdaExpr &lam, const std::string &name);
    // Nullable values (typechecker_null.cpp).
    void nullFacts(Expr &cond, bool whenTrue, std::vector<std::string> &out);
    bool assignsName(Stmt &s, const std::string &name);
    bool exprAssignsName(Expr &e, const std::string &name);
    void pushNarrowing(const std::vector<std::string> &names);
    void popNarrowing();
    std::vector<std::string> keepUnassigned(std::vector<std::string> facts, const std::vector<Stmt *> &region);
    bool narrowAfterGuard(Stmt &s, Block &block, size_t index);
    TypeRef checkUnwrap(CallExpr &e);
    std::optional<TypeRef> checkTypeNameCast(CallExpr &e, NameExpr &name);
    std::optional<TypeRef> nullableOf(const TypeRef &t) const;
    // `?.` lowers to a null guard returning a zero sentinel, so its result must be
    // a scalar/reference/enum (not a value-type struct or interface fat pointer).
    void checkOptionalResult(int line, int col, const TypeRef &t, bool allowVoid);

    // helpers
    void error(int line, int col, const std::string &msg);
    void warn(int line, int col, const std::string &msg);
    std::string nullHint(const TypeRef &from, const TypeRef &to) const;
    std::string maybeNullHint(const TypeRef &t) const;
    bool isAssignable(const TypeRef &from, const TypeRef &to) const;
    // Can a value of this type be stored in an `any`? (primitives, strings,
    // classes, interfaces, enums, functions, null — not structs/arrays/pointers)
    bool isBoxable(const TypeRef &t) const;
    static TypeRef numericPromote(const TypeRef &a, const TypeRef &b);
    bool checkAccess(Access a, const std::string &definingClass) const;
    void pushScope();
    void popScope(); // emits "unused variable" warnings for the scope
    void declareLocal(const std::string &name, const TypeRef &type, bool isParam,
                      bool isConst, int line, int col);
    std::optional<std::vector<std::string>> flattenNames(const Expr *e) const;
    void checkArgs(const std::vector<ExprPtr> &args,
                   const std::vector<TypeRef> &params, int line, int col,
                   const std::string &what);
    // Like checkArgs but the last `params` entry is a variadic element type that
    // accepts zero or more trailing arguments.
    void checkVariadicArgs(const std::vector<ExprPtr> &args,
                           const std::vector<TypeRef> &params, int line, int col,
                           const std::string &what);

    // A local binding tracked for type, const-ness, and use (for warnings).
public:
    struct LocalVar {
        TypeRef type;
        bool used = false;
        bool isParam = false;
        bool isConst = false;
        // A `T?` local seen as a T where a null check proved it holds a value;
        // `narrowedFrom` is its declared type.
        bool narrowed = false;
        TypeRef narrowedFrom;
        // `let f = fn(x: int, y: int = 2) => ...` (or a local `fn f`): the lambda, whose
        // defaults a call by this name may leave out. Such a name is not assigned again.
        const LambdaExpr *withDefaults = nullptr;
        int line = 0, col = 0;
        std::string name;
    };
    LocalVar *lookupLocal(const std::string &name);
    LocalVar *lookupLocalAt(const std::string &name, size_t &scopeIdx);
private:

    const Registry *reg_ = nullptr;
    std::vector<GravError> errors_;
    std::vector<GravError> warnings_;
    std::vector<std::unordered_map<std::string, LocalVar>> scopes_;
    const LambdaExpr *lambdaBound_ = nullptr;
    size_t namesWithDefaults_ = 0; // locals bound to a lambda with defaults so far (0: no lookups for them) // the lambda a `let` being checked binds (its defaults are allowed)
    bool recordBindings_ = false;
    std::vector<Binding> bindings_;
    std::vector<size_t> narrowScopes_; // indices of scopes opened by pushNarrowing

    std::string currentClass_; // FQ, empty in a free function
    std::string currentFunction_; // FQ of the free function being checked (with currentClass_: where inferences are recorded)
    std::string currentInferScope_; // a generic method instance's own (MethodDecl::inferScope), else empty
    std::string currentNs_;    // namespace context
    TypeRef currentReturn_;
    bool currentReturnsSelf_ = false; // in a method returning Self (see isSelfValue)
    // `self`, or a Self-returning call on it: what a method returning Self may return.
    bool isSelfValue(const Expr &e) const;
    // A block lambda without a return type infers it from its `return`s.
    bool inferringReturn_ = false;
    std::vector<TypeRef> inferredReturns_;
    bool inConstructor_ = false;
    bool inStatic_ = false;
    bool inAsync_ = false; // true while checking an `async fn` body
    int loopDepth_ = 0; // for validating break/continue
    std::vector<std::string> loopLabels_; // enclosing loops' labels ("" for none), innermost last
    void enterLoop(const std::string &label, int line, int col);
    void leaveLoop();
    // `match` on a data enum is replaced by an if/else chain (typechecker_match.cpp):
    // checkSwitch leaves the replacement here and checkBlock swaps it in.
    StmtPtr matchReplacement_;
    int matchCounter_ = 0;
    const ClassDecl *dataEnumOf(const TypeRef &t) const;
    void lowerDataEnumMatch(SwitchStmt &s, const TypeRef &subj, const ClassDecl &base);
    bool inDefer_ = false; // checking a `defer` body (no `return` allowed)
    struct LambdaCtx { LambdaExpr *lam; size_t scopeBase; };
    std::vector<LambdaCtx> lambdaStack_; // enclosing lambdas, innermost last
    void captureSelf();                  // records `self` as captured by the enclosing lambdas
    std::vector<std::string> valueMethodClasses(const TypeRef &t) const;   // `n.toHex()`: std.types.Integer, ...
    std::string conversionMethod(const TypeRef &src, const TypeRef &target) const;   // `d as float`: "toFloat"
    const TypeRef *expected_ = nullptr;  // expected type for the next lambda

public:
    const std::vector<GravError> &warnings() const { return warnings_; }
};

} // namespace grav

#endif // GRAV_SEMA_TYPECHECKER_H
