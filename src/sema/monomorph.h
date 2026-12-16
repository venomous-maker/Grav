#ifndef GRAV_SEMA_MONOMORPH_H
#define GRAV_SEMA_MONOMORPH_H

#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include "ast/ast.h"
#include "common/diagnostics.h"

namespace grav {

// Expands generic structs and free functions into concrete, monomorphized copies
// and rewrites every `Name<Args>` reference (types, struct literals, turbofish
// calls) to its mangled instance. Runs after parsing and before symbol building,
// mutating the program in place: generic templates are removed and the needed
// instances are appended. Generic classes are reported as unsupported.
struct InferenceTable;
// `inferred`: type arguments the checker inferred in an earlier pass, for calls
// inside generic instances (the rest are applied to the parsed program).
// Most methods of a generic class's instance are never called (List<User> has
// dozens), yet copying, checking and generating them is most of a large program's
// build. A LazyPlan, made from the last successful build of the same program
// (driver/lazy_cache), lists the instance methods that build used: in an instance
// it made too, of a class from the standard library or a package, every other
// method is copied as a signature only (MethodDecl::stub). A call the checker finds
// to one asks for it on the next pass (InferenceTable::methods). Programs' own
// generic classes, instances new since the last build, and builds without a plan
// are copied whole as before, so what the compiler reports never changes.
struct LazyPlan {
    std::unordered_set<std::string> instances;   // "List$User"
    std::unordered_set<std::string> methods;     // "List$User.sortBy"
    std::function<bool(int line)> isLibraryLine; // a line of the combined source in std or a package
};
std::vector<GravError> monomorphize(Program &program, const InferenceTable *inferred = nullptr,
                                    const LazyPlan *lazy = nullptr);

// A deep copy of an expression (for rewrites such as `obj[k] += v`).
ExprPtr cloneExpression(const Expr *e);

} // namespace grav

#endif // GRAV_SEMA_MONOMORPH_H
