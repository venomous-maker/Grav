cmake_minimum_required(VERSION 3.20)
project(Practice CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# gravc compiles the user's program on every run (the front end alone, once
# per generic-inference pass); an unoptimized gravc makes every grav command
# several times slower, with nothing to show for it. Default to a fast build
# unless the cache or the command line already set a type (an explicit
# -DCMAKE_BUILD_TYPE=Debug for working on the compiler itself still wins).
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
endif()

add_executable(gravc
        main.cpp
        src/driver/build_cache.cpp
        src/driver/progress.cpp
        src/driver/infer_cache.cpp
        src/driver/lazy_cache.cpp
        src/driver/modules.cpp
        src/driver/packages.cpp
        src/driver/format.cpp
        src/driver/format_layout.cpp
        src/driver/self_update.cpp
        src/driver/lintfix.cpp
        src/common/types.cpp
        src/ast/ast.cpp
        src/lexer/token.cpp
        src/lexer/lexer.cpp
        src/lexer/preprocess.cpp
        src/parser/parser_core.cpp
        src/parser/parser_stmt.cpp
        src/parser/parser_expr.cpp
        src/parser/parser_enum.cpp
        src/sema/monomorph.cpp
        src/sema/symbols.cpp
        src/sema/symbols_ctors.cpp
        src/sema/typechecker.cpp
        src/sema/typechecker_expr.cpp
        src/sema/typechecker_ops.cpp
        src/sema/typechecker_lambda.cpp
        src/sema/typechecker_null.cpp
        src/sema/typechecker_props.cpp
        src/sema/typechecker_infer.cpp
        src/sema/typechecker_args.cpp
        src/sema/cells.cpp
        src/sema/sanitize.cpp
        src/sema/enums.cpp
        src/sema/entry.cpp
        src/sema/typechecker_match.cpp
        src/sema/lints.cpp
        src/sema/throws.cpp
        src/codegen/prune.cpp
        src/codegen/fold.cpp
        src/codegen/mangle.cpp
        src/codegen/codegen_runtime.cpp
        src/codegen/codegen_faults.cpp
        src/codegen/codegen_display.cpp
        src/codegen/codegen_types.cpp
        src/codegen/codegen_flow.cpp
        src/codegen/codegen_dispatch.cpp
        src/codegen/codegen_lambda.cpp
        src/codegen/codegen_null.cpp
        src/codegen/codegen_order.cpp
        src/codegen/codegen_arc.cpp
        src/codegen/codegen_func.cpp
        src/codegen/codegen_stmt.cpp
        src/codegen/codegen_expr.cpp
)
target_include_directories(gravc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
# `import "std"` falls back to this tree's lib/ when no installed copy is found.
target_compile_definitions(gravc PRIVATE GRAV_SOURCE_STD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/lib" GRAV_VERSION="1.25.1")

# `cmake --install build --prefix ~/.local` installs bin/grav and share/grav/lib.
install(PROGRAMS $<TARGET_FILE:gravc> DESTINATION bin RENAME grav)
install(DIRECTORY lib/ DESTINATION share/grav/lib FILES_MATCHING PATTERN "*.grav" PATTERN "*.md")
