#include "sema/entry.h"

#include "lexer/lexer.h"
#include "lexer/preprocess.h"
#include "parser/parser.h"

namespace grav {

namespace {

// `Array<string>`, as written (`Array`, or a qualified name ending in `.Array`).
bool isStringArray(const TypeRef &t) {
    if (t.kind != TypeRef::Kind::Named || t.args.size() != 1 || t.args[0].kind != TypeRef::Kind::String) return false;
    const std::string &n = t.name;
    return n == "Array" || (n.size() > 6 && n.compare(n.size() - 6, 6, ".Array") == 0);
}

bool isPlainInt(const TypeRef &t) {
    return t.kind == TypeRef::Kind::Int && (t.bits == 0 || t.bits == 32) && !t.isUnsigned;
}

// The statements that fill `name` with the arguments: parsed from Grav source.
std::vector<StmtPtr> argsPrologue(const Param &p, int line, int col) {
    std::string src = "fn __grav_entry() {\n"
                      "    let " + p.name + ": Array<string> = []\n"
                      "    for (__grav_argi in 1..argc()) { " + p.name + ".push(argv(__grav_argi)) }\n"
                      "}\n";
    Lexer lexer(src);
    Parser parser(preprocess(lexer.tokenize()));
    Program snippet = parser.parseProgram();
    std::vector<StmtPtr> out;
    for (auto &d : snippet.decls) {
        auto *f = as<FunctionDecl>(d.get());
        if (!f) continue;
        for (auto &st : f->body.statements) {
            st->line = line;
            st->col = col;
            if (auto *loop = as<ForInStmt>(st.get()))
                for (auto &inner : loop->body.statements) { inner->line = line; inner->col = col; }
            if (auto *let = as<LetStmt>(st.get())) {
                let->declaredType = p.type;      // (as the program wrote it)
                let->quietUnused = true;          // (an unused `args` was never a warning)
            }
            out.push_back(std::move(st));
        }
    }
    return out;
}

} // namespace

std::vector<GravError> checkEntryPoint(Program &program) {
    std::vector<GravError> errors;
    FunctionDecl *main = nullptr;
    for (auto &d : program.decls) {
        auto *fn = as<FunctionDecl>(d.get());
        if (!fn || fn->fqName != "main") continue;
        if (main) {
            errors.emplace_back("check", fn->line, fn->col,
                                "a program has one 'main'; this is a second");
            continue;
        }
        main = fn;
    }
    if (!main) return errors;
    auto bad = [&](const std::string &m) { errors.emplace_back("check", main->line, main->col, m); };
    const std::string forms = "'main' takes no parameters, or one 'args: Array<string>' (the command-line arguments)";
    if (!main->typeParams.empty()) bad("'main' cannot be generic");
    if (main->params.size() > 1) bad(forms);
    else if (main->params.size() == 1) {
        const Param &p = main->params[0];
        if (p.variadic || p.defaultValue || !isStringArray(p.type)) bad(forms);
    }
    bool voidRet = main->returnType.kind == TypeRef::Kind::Void;
    if (main->isAsync && !voidRet) bad("an async 'main' returns nothing (use 'fn main() -> int' for an exit status)");
    else if (!voidRet && !isPlainInt(main->returnType)) bad("'main' returns nothing, or an 'int' exit status");
    if (!errors.empty() || main->params.empty()) return errors;

    auto prologue = argsPrologue(main->params[0], main->line, main->col);
    main->params.clear();
    main->body.statements.insert(main->body.statements.begin(), std::make_move_iterator(prologue.begin()),
                                 std::make_move_iterator(prologue.end()));
    return errors;
}

} // namespace grav
