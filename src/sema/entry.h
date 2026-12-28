// The program's entry point: `fn main()` or `fn main(args: Array<string>)`,
// returning nothing or an `int` exit status. Checked right after parsing; a
// main that takes `args` gets them as a local filled from the command line
// (without the program's name), so the C `main` always calls it with none.
#ifndef GRAV_SEMA_ENTRY_H
#define GRAV_SEMA_ENTRY_H

#include "ast/ast.h"
#include "common/diagnostics.h"

#include <vector>

namespace grav {

std::vector<GravError> checkEntryPoint(Program &program);

} // namespace grav

#endif // GRAV_SEMA_ENTRY_H
