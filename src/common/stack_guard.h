// A bound on how deep the compiler recurses, by the stack it has used.
//
// The parser, the type checker and the code generator recurse once per level of
// nesting in the source: parentheses, blocks, and also a long flat chain such as
// `1+1+...+1`, which is one level per operator. Without a bound, a small hostile
// file ends gravc with SIGSEGV (or, run as a service, takes the service with it).
// gravc runs on a large stack (main.cpp), and these walks give up with a
// diagnostic once they have used kStackBudget of it: the rest is left for the
// passes that walk the same tree without a check of their own.
#ifndef GRAV_COMMON_STACK_GUARD_H
#define GRAV_COMMON_STACK_GUARD_H

#include <cstddef>
#include <cstdint>

#include "common/diagnostics.h"

namespace grav {

// What one thread's walks may use: 64 MB (some 30,000 levels; real code needs tens).
constexpr std::size_t kStackBudget = std::size_t(64) << 20;
// The stack gravc itself runs on (main.cpp): eight times the budget.
constexpr std::size_t kCompilerStack = std::size_t(512) << 20;

// Where this thread's stack starts (set once, near the top of the thread).
inline thread_local const char *gStackBase = nullptr;
inline thread_local std::size_t gStackBudget = kStackBudget;

// `stack`: the size of this thread's stack (the budget is an eighth of it, at most kStackBudget).
inline void stackGuardInit(std::size_t stack = kCompilerStack) {
    char here;
    gStackBase = &here;
    gStackBudget = stack / 8 < kStackBudget ? stack / 8 : kStackBudget;
}

// Throws a GravError at (line, col) once this thread has used more than the budget.
inline void stackCheck(const char *stage, int line, int col) {
    char here;
    if (!gStackBase) { gStackBase = &here; return; }
    std::uintptr_t a = reinterpret_cast<std::uintptr_t>(gStackBase), b = reinterpret_cast<std::uintptr_t>(&here);
    std::size_t used = a > b ? a - b : b - a;
    if (used > gStackBudget)
        throw GravError(stage, line, col,
                        "this code is nested too deeply for the compiler (simplify it, or split a very long "
                        "expression into several statements)");
}

} // namespace grav

#endif // GRAV_COMMON_STACK_GUARD_H
