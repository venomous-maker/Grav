// What can throw: whether running some statements may let an exception out, by
// following the calls they make to the `throw`s in the program and the library.
// Run-time faults (an index out of range, a division by zero, a failed `as`) and running
// out of memory are not counted: nearly every line has one that never happens. Used by
// the lints.
#ifndef GRAV_SEMA_THROWS_H
#define GRAV_SEMA_THROWS_H

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "ast/ast.h"

namespace grav {

class Throws {
public:
    explicit Throws(Program &program) : program_(program) {}
    // What in `st`, from statement `from` on, can throw out of it: "the `throw`" or
    // "`load(...)`"; "" when nothing found can.
    std::string from(std::vector<StmtPtr> &st, size_t from);
    // The class, or the base it inherits from, that has a destructor.
    bool hasDestructor(const std::string &cls);

private:
    Program &program_;
    bool indexed_ = false;
    std::unordered_map<std::string, std::vector<FunctionDecl *>> fns_;
    std::unordered_map<std::string, ClassDecl *> classes_;
    std::unordered_map<std::string, std::vector<ClassDecl *>> children_; // class or interface -> its own
    std::map<const Block *, bool> known_;

    void index();
    ClassDecl *cls(const std::string &name);
    bool body(Block &b);
    bool stmt(Stmt &s, bool direct, std::string &what);
    bool expr(Expr &e, bool direct);
    bool method(const std::string &cls, const std::string &name, bool virt);
    bool overridden(const std::string &cls, const std::string &name, int depth);
};

} // namespace grav

#endif // GRAV_SEMA_THROWS_H
