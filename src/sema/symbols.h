#ifndef GRAV_SEMA_SYMBOLS_H
#define GRAV_SEMA_SYMBOLS_H

#include <string>
#include <unordered_map>
#include <vector>

#include "ast/ast.h"
#include "common/diagnostics.h"
#include "common/types.h"

namespace grav {

struct FieldInfo {
    Access access;
    bool isReadonly;
    std::string name;
    TypeRef type;            // canonical
    std::string definingClass; // FQ
    bool isWeak = false;       // a weak reference (class types only)
};

enum class AccessorKind { None, Getter, Setter, Delegate };

struct MethodInfo {
    std::string name;       // internal name (unique per signature; overloads are suffixed)
    std::string sourceName; // name as written in the source
    Access access = Access::Public;
    bool isStatic = false;
    bool isAbstract = false;         // declared 'abstract' (no body, must override)
    bool isFinal = false;            // declared 'final' (cannot be overridden)
    std::vector<TypeRef> paramTypes; // canonical
    std::vector<std::string> paramNames;
    TypeRef returnType;              // canonical
    bool isVariadic = false;         // the last parameter is `...name: T` (its type here is T)
    bool returnsSelf = false;        // `-> Self` in a class (returnType is then the defining class)
    std::string definingClass;      // FQ
    MethodDecl *decl = nullptr;      // AST node (for body); null for interface/synthetic
    bool hasBody = false;
    bool stub = false;               // MethodDecl::stub: its body was not copied
    // Synthetic accessor info (auto-generated getter/setter for a private field).
    AccessorKind accessor = AccessorKind::None;
    std::string accessorField;       // the field this accessor reads/writes (or delegates to)
    std::string delegateClass;       // FQ class whose method a Delegate forwards to
};

// One virtual-dispatch slot in a class hierarchy. `slotOwner` is the class that
// first introduced the method name; the slot keeps its position across the whole
// hierarchy so a base pointer's vtable view stays layout-compatible.
struct VTableSlot {
    std::string name;
    std::string slotOwner; // FQ class that introduced the slot
};

struct ClassInfo {
    std::string fqName;
    bool isAbstract = false;
    std::string baseClass;                 // FQ, empty if none
    std::vector<std::string> extraBases;   // FQ secondary bases (multiple inheritance)
    std::vector<std::string> interfaces;   // FQ
    std::vector<FieldInfo> fields;         // own fields only (declared order)
    std::vector<MethodInfo> methods;       // own methods only
    ConstructorDecl *constructor = nullptr;
    bool hasConstructor = false;
    std::vector<ConstructorDecl *> ctors;  // every constructor overload, index = C suffix
    DestructorDecl *destructor = nullptr; // own `destructor() { ... }`, if any
    bool isFinal = false;                 // `final class`
    std::vector<VTableSlot> slots;         // full hierarchy, base-first
    ClassDecl *decl = nullptr;
};

struct InterfaceInfo {
    std::string fqName;
    std::vector<MethodInfo> methods; // signatures
    InterfaceDecl *decl = nullptr;
};

// A plain value type: just an ordered list of fields.
struct StructInfo {
    std::string fqName;
    std::vector<FieldInfo> fields; // declared order
    StructDecl *decl = nullptr;
};

// An enumeration: an ordered list of constant names (lowered to C ints).
struct EnumInfo {
    std::string fqName;
    std::vector<std::string> members; // declared order
    EnumDecl *decl = nullptr;
};

// A transparent type alias. `target` is the fully-canonical type it expands to
// (computed in dependency order during canonicalization).
struct AliasInfo {
    std::string fqName;
    TypeRef target;            // canonical (after canonicalize())
    TypeAliasDecl *decl = nullptr;
    int state = 0;             // 0 unseen, 1 resolving (cycle guard), 2 done
};

struct FunctionInfo {
    std::string fqName;
    bool isAsync = false; // callers receive Future<returnType>
    bool isVariadic = false; // last param collects trailing args (its elem type)
    std::vector<TypeRef> paramTypes;
    std::vector<std::string> paramNames;
    TypeRef returnType;
    FunctionDecl *decl = nullptr;
    int overloadIndex = 0; // 0 first; >0 distinguishes later overloads of the name
};

// A module-level global (`const`/`let`) or a class `static` field. Both lower to
// a C global; `cName` is the identifier emitted for it.
struct GlobalInfo {
    std::string fqName;
    TypeRef type;          // canonical
    bool isConst = false;
    std::string cName;     // C identifier
    Access access = Access::Public;
    std::string ownerClass; // FQ class for a static field, empty for a global
    int line = 0, col = 0;
};

// Owns the symbol tables and performs name/type resolution. Built in two passes
// (register, then canonicalize) before type checking begins.
class Registry {
public:
    // Returns accumulated errors (also queryable via errors()).
    const std::vector<GravError> &build(Program &program);
    const std::vector<GravError> &errors() const { return errors_; }

    // All registered classes, for whole-program analyses (e.g. which classes can
    // ever be the target of a `weak` reference).
    const std::unordered_map<std::string, ClassInfo> &allClasses() const { return classes_; }
    const std::unordered_map<std::string, StructInfo> &allStructs() const { return structs_; }
    bool isClass(const std::string &fq) const { return classes_.count(fq) != 0; }
    bool isInterface(const std::string &fq) const { return interfaces_.count(fq) != 0; }
    bool isStruct(const std::string &fq) const { return structs_.count(fq) != 0; }
    bool isEnum(const std::string &fq) const { return enums_.count(fq) != 0; }
    bool isAlias(const std::string &fq) const { return aliases_.count(fq) != 0; }
    bool isType(const std::string &fq) const {
        return isClass(fq) || isInterface(fq) || isStruct(fq) || isEnum(fq);
    }

    const ClassInfo *cls(const std::string &fq) const;
    const InterfaceInfo *iface(const std::string &fq) const;
    const StructInfo *strct(const std::string &fq) const;
    const EnumInfo *en(const std::string &fq) const;
    const FunctionInfo *func(const std::string &fq) const;
    // All overloads registered under one fully-qualified name (declaration order).
    const std::vector<FunctionInfo> &funcOverloads(const std::string &fq) const;
    const GlobalInfo *global(const std::string &fq) const;

    // Is `member` a constant of enum `enumFq`?
    bool hasEnumMember(const std::string &enumFq, const std::string &member) const;
    // Resolve a (possibly qualified/unqualified) global name to its FQ. "" if none.
    std::string resolveGlobal(const std::string &name, const std::string &nsContext) const;
    // The static field `Class.name` (walking the inheritance chain). null if none.
    const GlobalInfo *findStaticField(const std::string &classFq,
                                      const std::string &name) const;

    // Resolve a (possibly dotted, possibly unqualified) class/interface name in
    // a namespace context to its FQ name. Returns "" if not found.
    std::string resolveType(const std::string &name, const std::string &nsContext) const;
    // Resolve a (possibly dotted/unqualified) name to a type *or* alias FQ name.
    std::string resolveTypeOrAlias(const std::string &name, const std::string &nsContext) const;
    // Canonicalize a written type in a namespace context: resolves named parts to
    // their FQ form and fully expands type aliases (recursing through pointers and
    // arrays). Sets ok=false (and returns Error) if any named part is unknown.
    TypeRef resolveCanonical(const TypeRef &t, const std::string &nsContext, bool &ok) const;
    bool structHoldsRefs(const std::string &fq) const;
    std::string typeProblem(const TypeRef &t, const std::string &nsContext) const;
    // Resolve a free function name. Returns "" if not found.
    std::string resolveFunc(const std::string &name, const std::string &nsContext) const;
    // Is `name` (in nsContext) a known namespace prefix?
    std::string resolveNamespace(const std::string &name, const std::string &nsContext) const;

    // Field lookup on a struct type (structs have no inheritance).
    const FieldInfo *findStructField(const std::string &structFq,
                                     const std::string &name) const;

    // Field / method lookup that walks the inheritance chain.
    const FieldInfo *findField(const std::string &classFq, const std::string &name) const;
    const MethodInfo *findMethod(const std::string &classFq, const std::string &name) const;
    // Every overload an interface declares under a name as written.
    std::vector<const MethodInfo *> findInterfaceMethods(const std::string &ifaceFq,
                                                         const std::string &sourceName) const;
    const MethodInfo *findInterfaceMethod(const std::string &ifaceFq,
                                          const std::string &name) const;
    // Every method callable as `sourceName` on `classFq` (its own and inherited,
    // overrides collapsed to the most-derived), for overload resolution.
    std::vector<const MethodInfo *> findMethodsBySource(const std::string &classFq,
                                                        const std::string &sourceName) const;
    // The class method (internal name) that implements interface method `want`
    // for `classFq` — same source name and signature (`Self` = the class). "" if none.
    std::string implementingMethod(const std::string &classFq, const MethodInfo &want) const;
    // Most-derived class (at or above classFq) that defines `method`.
    std::string findMethodImpl(const std::string &classFq, const std::string &name) const;

    // Does any subclass of `classFq` provide a different implementation of
    // `name` than `classFq` itself resolves to? When not, a call through a
    // `classFq`-typed receiver can be devirtualized into a direct call.
    bool isOverridden(const std::string &classFq, const std::string &name) const;
    // Whether any interface declares a method named `sourceName` (as written).
    bool interfaceDeclares(const std::string &sourceName) const;
    // Nearest class at or above `classFq` that declares a destructor ("" if none).
    std::string findDestructor(const std::string &classFq) const;

    // Is `sub` the same as or a subclass of `base`?
    bool isSubclass(const std::string &sub, const std::string &base) const;
    // Does class `classFq` conform to interface `ifaceFq`?
    bool classImplements(const std::string &classFq, const std::string &ifaceFq) const;

    // Namespace prefix (FQ minus final segment); "" when top-level.
    static std::string namespaceOf(const std::string &fqName);

    // The `use` table the resolve*() calls consult (and the names they looked up).
    const UseTable &uses() const { return uses_; }
    // Is `fq` a declared type, alias, function or global?
    bool declares(const std::string &fq) const {
        return isType(fq) || isAlias(fq) || functions_.count(fq) || globals_.count(fq);
    }

private:
    UseTable uses_; // `use` declarations, consulted by every resolve*()
    void registerDecls(Program &program);
    void canonicalize();
    void canonicalizeAliases();
    TypeRef resolveAlias(const std::string &fq); // expands one alias (cycle-guarded)
    void assignMethodNames(); // give overloads distinct internal names
    void synthesizeAccessors();
    void synthesizeDelegates(); // forwarders for `uses` composition
    void inheritConstructors(); // implicit parent constructors and super() calls
    TypeRef canonType(const TypeRef &t, const std::string &nsContext, int line, int col);
    void computeSlots();
    void checkHierarchies();
    void checkStructCycles();
    void error(int line, int col, const std::string &msg);

    std::unordered_map<std::string, ClassInfo> classes_;
    std::unordered_map<std::string, InterfaceInfo> interfaces_;
    std::unordered_map<std::string, StructInfo> structs_;
    std::unordered_map<std::string, EnumInfo> enums_;
    std::unordered_map<std::string, AliasInfo> aliases_;
    std::unordered_map<std::string, FunctionInfo> functions_; // first overload per name
    std::unordered_map<std::string, std::vector<FunctionInfo>> funcOverloads_; // all overloads
    std::unordered_map<std::string, GlobalInfo> globals_; // by FQ name
    std::vector<std::string> namespaces_; // known namespace prefixes
    mutable std::unordered_map<std::string, bool> overrideCache_; // keyed "Class:method"
    // Each class's direct subclasses (by baseClass), made on first use and again
    // when classes were added since: isOverridden walks a class's descendants
    // instead of testing every class in the program.
    mutable std::unordered_map<std::string, std::vector<std::string>> children_;
    mutable size_t childrenOf_ = static_cast<size_t>(-1); // classes_.size() when children_ was made
    const std::vector<std::string> &directSubclasses(const std::string &fq) const;
    std::vector<GravError> errors_;
};

} // namespace grav

#endif // GRAV_SEMA_SYMBOLS_H
