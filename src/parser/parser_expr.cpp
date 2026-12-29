#include "common/stack_guard.h"
#include "parser/parser.h"
#include "lexer/lexer.h"

#include <charconv>
#include <utility>

#include "common/diagnostics.h"

namespace grav {

namespace {
template <typename T>
std::unique_ptr<T> at(const Token &tok) {
    auto e = std::make_unique<T>();
    e->line = tok.line;
    e->col = tok.col;
    return e;
}
} // namespace

// A branch of an `if`/`try` used as a value: `{ statements; value }` (its last
// statement gives the value) or a bare expression. Becomes statements that return it.
Block Parser::parseValueBranch(const char *what) {
    Block b;
    if (check(TokenType::LBrace)) {
        const Token &open = peek();
        b = parseBlock();
        if (b.statements.empty()) fail(open, std::string("an empty block gives no value for ") + what);
        StmtPtr &last = b.statements.back();
        if (auto *es = as<ExprStmt>(last.get())) {
            auto ret = std::make_unique<ReturnStmt>();
            ret->line = es->line; ret->col = es->col;
            ret->value = std::move(es->expr);
            last = std::move(ret);
        } else if (!as<ReturnStmt>(last.get()) && !as<ThrowStmt>(last.get())) {
            fail(open, std::string("the last statement of a block giving ") + what +
                           " must be its value (an expression), or throw");
        }
        return b;
    }
    const Token &t = peek();
    auto ret = at<ReturnStmt>(t);
    ret->value = parseExpression();
    b.statements.push_back(std::move(ret));
    return b;
}

// `if (c) a else b` as a value; `else if` chains. The branches become an if
// statement in a lambda called on the spot (like a `match` expression).
StmtPtr Parser::parseIfValue() {
    const Token &kw = advance(); // 'if'
    auto st = at<IfStmt>(kw);
    expect(TokenType::LParen, "after 'if'");
    st->cond = parseExpression();
    expect(TokenType::RParen, "after the condition");
    st->thenBlock = parseValueBranch("an 'if' value");
    if (!matchToken(TokenType::Else)) fail(peek(), "an 'if' used as a value needs an 'else'");
    if (check(TokenType::If)) {
        st->elseStmt = parseIfValue();
    } else {
        auto blk = at<BlockStmt>(previous());
        blk->block = parseValueBranch("an 'if' value");
        st->elseStmt = std::move(blk);
    }
    return st;
}

ExprPtr Parser::parseExpression() {
    stackCheck("parse", peek().line, peek().col);
    return parseTernary();
}

// The span from token `start` to the last one consumed (for lint fixes).
void Parser::spanFrom(Expr &e, size_t start) {
    noteDepth(e);
    if (start >= tokens_.size() || pos_ == 0 || pos_ <= start) return;
    const Token &a = tokens_[start];
    const Token &b = tokens_[pos_ - 1];
    if (a.endLine == 0 || b.endLine == 0) return;              // (made inside a string's ${...})
    e.sline = a.line; e.scol = a.col; e.eline = b.endLine; e.ecol = b.endCol;
}

// An expression nested deeper than this is refused. Every pass after the parser walks
// the tree once per level (and freeing it does too), so the bound keeps all of them
// well inside the stack: a long flat chain such as 1+1+...+1 is one level per operator.
// Real code nests tens of levels; generated code that needs more can use statements.
static constexpr int kMaxExprDepth = 50000;

int Parser::noteDepth(Expr &e) {
    if (e.depth > 0) return e.depth;
    stackCheck("parse", e.line, e.col);
    int d = 0;
    forEachChildExpr(e, [&](Expr &c) { d = std::max(d, noteDepth(c)); });
    e.depth = d + 1;
    if (e.depth > kMaxExprDepth)
        throw GravError("parse", e.line, e.col,
                        "this expression nests more than " + std::to_string(kMaxExprDepth) +
                            " levels deep (each operator in a chain is one): split it into several statements");
    return e.depth;
}

ExprPtr Parser::parseTernary() {
    size_t st = pos_;
    ExprPtr e = parseTernaryInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseTernaryInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr cond = parseCoalesce();
    if (!check(TokenType::Question)) return cond;
    const Token &q = advance(); // '?'
    auto e = at<TernaryExpr>(q);
    e->cond = std::move(cond);
    e->thenExpr = parseExpression();
    expect(TokenType::Colon, "in a ternary expression");
    e->elseExpr = parseTernary(); // right-associative
    return e;
}

ExprPtr Parser::parseCoalesce() {
    size_t st = pos_;
    ExprPtr e = parseCoalesceInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseCoalesceInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseOr();
    while (check(TokenType::QuestionQuestion)) {
        const Token &opTok = advance();
        auto e = at<CoalesceExpr>(opTok);
        e->left = std::move(left);
        e->right = parseOr();
        left = std::move(e);
        spanFrom(*left, st__);
    }
    return left;
}

ExprPtr Parser::parseOr() {
    size_t st = pos_;
    ExprPtr e = parseOrInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseOrInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseAnd();
    while (check(TokenType::PipePipe)) {
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::Or;
        bin->left = std::move(left);
        bin->right = parseAnd();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
    return left;
}

ExprPtr Parser::parseAnd() {
    size_t st = pos_;
    ExprPtr e = parseAndInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseAndInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseBitOr();
    while (check(TokenType::AmpAmp)) {
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::And;
        bin->left = std::move(left);
        bin->right = parseBitOr();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
    return left;
}

ExprPtr Parser::parseBitOr() {
    size_t st = pos_;
    ExprPtr e = parseBitOrInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseBitOrInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseBitXor();
    while (check(TokenType::Pipe)) {
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::BitOr;
        bin->left = std::move(left);
        bin->right = parseBitXor();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
    return left;
}

ExprPtr Parser::parseBitXor() {
    size_t st = pos_;
    ExprPtr e = parseBitXorInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseBitXorInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseBitAnd();
    while (check(TokenType::Caret)) {
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::BitXor;
        bin->left = std::move(left);
        bin->right = parseBitAnd();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
    return left;
}

ExprPtr Parser::parseBitAnd() {
    size_t st = pos_;
    ExprPtr e = parseBitAndInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseBitAndInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseComparison();
    // A line-leading `&` is address-of starting a new statement, not binary AND.
    while (check(TokenType::Amp) && !onNewLine()) {
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::BitAnd;
        bin->left = std::move(left);
        bin->right = parseComparison();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
    return left;
}

ExprPtr Parser::parseComparison() {
    size_t st = pos_;
    ExprPtr e = parseComparisonInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseComparisonInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseShift();
    for (;;) {
        BinaryOp op;
        switch (peek().type) {
            case TokenType::EqEq: op = BinaryOp::Eq; break;
            case TokenType::NotEq: op = BinaryOp::NotEq; break;
            case TokenType::Greater: op = BinaryOp::Greater; break;
            case TokenType::Less: op = BinaryOp::Less; break;
            case TokenType::GreaterEq: op = BinaryOp::GreaterEq; break;
            case TokenType::LessEq: op = BinaryOp::LessEq; break;
            default: return left;
        }
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = op;
        bin->left = std::move(left);
        bin->right = parseShift();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
}

ExprPtr Parser::parseShift() {
    size_t st = pos_;
    ExprPtr e = parseShiftInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseShiftInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseAdditive();
    for (;;) {
        BinaryOp op;
        if (check(TokenType::ShiftLeft)) op = BinaryOp::Shl;
        else if (check(TokenType::ShiftRight)) op = BinaryOp::Shr;
        else return left;
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = op;
        bin->left = std::move(left);
        bin->right = parseAdditive();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
}

ExprPtr Parser::parseAdditive() {
    size_t st = pos_;
    ExprPtr e = parseAdditiveInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseAdditiveInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseMultiplicative();
    for (;;) {
        // A line-leading `+`/`-` begins a new statement (unary), not a binary op.
        if ((check(TokenType::Plus) || check(TokenType::Minus)) && onNewLine())
            return left;
        BinaryOp op;
        if (check(TokenType::Plus)) op = BinaryOp::Add;
        else if (check(TokenType::Minus)) op = BinaryOp::Sub;
        else return left;
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = op;
        bin->left = std::move(left);
        bin->right = parseMultiplicative();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
}

ExprPtr Parser::parseMultiplicative() {
    size_t st = pos_;
    ExprPtr e = parseMultiplicativeInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseMultiplicativeInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parsePower();
    for (;;) {
        // A line-leading `*` is a dereference starting a new statement.
        if (check(TokenType::Star) && onNewLine()) return left;
        BinaryOp op;
        if (check(TokenType::Star)) op = BinaryOp::Mul;
        else if (check(TokenType::Slash)) op = BinaryOp::Div;
        else if (check(TokenType::Percent)) op = BinaryOp::Mod;
        else return left;
        const Token &opTok = advance();
        auto bin = at<BinaryExpr>(opTok);
        bin->op = op;
        bin->left = std::move(left);
        bin->right = parsePower();
        left = std::move(bin);
        spanFrom(*left, st__);
    }
}

// `a ** b` — exponentiation, right-associative, binding tighter than `*`. Written
// as two adjacent `*` tokens (the lexer keeps `**` apart so `T**` types still work).
ExprPtr Parser::parsePower() {
    size_t st = pos_;
    ExprPtr e = parsePowerInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parsePowerInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseAsIs();
    if (check(TokenType::Star) && !onNewLine() && peekAt(1).type == TokenType::Star &&
        peekAt(1).line == peek().line && peekAt(1).col == peek().col + 1) {
        const Token &opTok = advance();
        advance(); // second '*'
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::Pow;
        bin->left = std::move(left);
        bin->right = parsePower();
        return bin;
    }
    return left;
}

// `expr as Type` (cast) and `expr is ClassName` (RTTI test). Left-associative.
ExprPtr Parser::parseAsIs() {
    size_t st = pos_;
    ExprPtr e = parseAsIsInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseAsIsInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr left = parseUnary();
    for (;;) {
        if (check(TokenType::As)) {
            const Token &kw = advance();
            auto e = at<AsExpr>(kw);
            e->operand = std::move(left);
            typeAfterOperator_ = true;
            e->target = parseType("after 'as'");
            typeAfterOperator_ = false;
            left = std::move(e);
            spanFrom(*left, st__);
        } else if (check(TokenType::Is)) {
            const Token &kw = advance();
            auto e = at<IsExpr>(kw);
            e->operand = std::move(left);
            typeAfterOperator_ = true;
            e->target = parseType("after 'is'");
            typeAfterOperator_ = false;
            if (e->target.isNamed()) e->typeName = e->target.name;
            left = std::move(e);
            spanFrom(*left, st__);
        } else {
            return left;
        }
    }
}

// Lookahead for a C-style cast `( Type )value`. `pos_` is at the '('.
bool Parser::looksLikeCast() const {
    size_t i = pos_ + 1;
    if (i >= tokens_.size()) return false;
    TokenType t0 = tokens_[i].type;
    bool primitive = t0 == TokenType::KwInt || t0 == TokenType::KwFloat ||
                     t0 == TokenType::KwBool || t0 == TokenType::KwString ||
                     t0 == TokenType::KwVoid;
    bool named = t0 == TokenType::Identifier;
    // Built-in type names (`long`, `uint`, `byte`, `double`, …) are identifiers
    // lexically but always mean the type here.
    if (named && builtinTypeName(tokens_[i].lexeme)) { primitive = true; named = false; }
    if (!primitive && !named) return false;
    ++i; // consume first type token
    if (named)
        while (i + 1 < tokens_.size() && tokens_[i].type == TokenType::Dot &&
               tokens_[i + 1].type == TokenType::Identifier)
            i += 2;
    while (i < tokens_.size() && tokens_[i].type == TokenType::Star) ++i; // pointers
    if (i >= tokens_.size() || tokens_[i].type != TokenType::RParen) return false;
    ++i; // past ')'
    if (i >= tokens_.size()) return false;
    switch (tokens_[i].type) {
        // Unambiguous value starters -> a cast.
        case TokenType::Identifier: case TokenType::IntLiteral:
        case TokenType::FloatLiteral: case TokenType::StringLiteral:
        case TokenType::True: case TokenType::False: case TokenType::Null:
        case TokenType::Self: case TokenType::Super: case TokenType::New:
        case TokenType::LParen:
        case TokenType::Bang: case TokenType::Tilde: case TokenType::CBlock:
            return true;
        // `-`, `*`, `&` are also binary ops; only a primitive type disambiguates
        // them (a value can't be named `int`), so `(Foo) - x` stays a subtraction.
        case TokenType::Minus: case TokenType::Star: case TokenType::Amp:
            return primitive;
        default:
            return false;
    }
}

ExprPtr Parser::parseUnary() {
    stackCheck("parse", peek().line, peek().col);
    size_t st = pos_;
    ExprPtr e = parseUnaryInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parseUnaryInner() {
    size_t st__ = pos_;
    (void)st__;
    if (check(TokenType::LParen) && looksLikeCast()) {
        const Token &lp = advance(); // '('
        TypeRef ty = parseType("for the cast");
        expect(TokenType::RParen, "after the cast type");
        auto e = at<AsExpr>(lp);
        e->target = ty;
        e->operand = parseUnary();
        return e;
    }
    if (check(TokenType::Minus)) {
        const Token &opTok = advance();
        auto zero = at<IntLiteralExpr>(opTok);
        zero->value = 0;
        zero->raw = "0";
        auto bin = at<BinaryExpr>(opTok);
        bin->op = BinaryOp::Sub;
        bin->left = std::move(zero);
        bin->right = parseUnary();
        return bin;
    }
    if (check(TokenType::Bang)) {
        const Token &opTok = advance();
        auto u = at<UnaryExpr>(opTok);
        u->op = UnaryOp::Not;
        u->operand = parseUnary();
        return u;
    }
    if (check(TokenType::Tilde)) {
        const Token &opTok = advance();
        auto u = at<UnaryExpr>(opTok);
        u->op = UnaryOp::BitNot;
        u->operand = parseUnary();
        return u;
    }
    if (check(TokenType::Await)) {
        const Token &opTok = advance();
        auto a = at<AwaitExpr>(opTok);
        a->operand = parseUnary();
        return a;
    }
    if (check(TokenType::Amp)) { // &lvalue -> address-of
        const Token &opTok = advance();
        auto a = at<AddrOfExpr>(opTok);
        a->operand = parseUnary();
        return a;
    }
    if (check(TokenType::Star)) { // *ptr -> dereference
        const Token &opTok = advance();
        auto d = at<DerefExpr>(opTok);
        d->operand = parseUnary();
        return d;
    }
    if (check(TokenType::PlusPlus) || check(TokenType::MinusMinus)) {
        const Token &opTok = advance();
        auto e = at<IncDecExpr>(opTok);
        e->isIncrement = (opTok.type == TokenType::PlusPlus);
        e->isPrefix = true;
        e->target = parseUnary();
        checkCapturedWrite(*e->target, opTok);
        return e;
    }
    return parsePostfix();
}

std::vector<ExprPtr> Parser::parseArguments() {
    std::vector<ExprPtr> args;
    bool spread = false; // (a call inside an argument sets lastArgsSpread_ for itself)
    expect(TokenType::LParen, "to begin the argument list");
    if (!check(TokenType::RParen)) {
        do {
            // `...xs` — spread an array into the variadic parameter (last argument only).
            if (matchToken(TokenType::Ellipsis)) {
                args.push_back(parseExpression());
                spread = true;
                if (check(TokenType::Comma)) fail(peek(), "a spread argument '...' must be the last argument");
                continue;
            }
            // `name: value` — a named argument.
            if (check(TokenType::Identifier) && pos_ + 1 < tokens_.size() &&
                tokens_[pos_ + 1].type == TokenType::Colon) {
                const Token &n = advance();
                advance(); // ':'
                auto na = at<NamedArgExpr>(n);
                na->name = n.lexeme;
                na->value = parseExpression();
                args.push_back(std::move(na));
            } else {
                args.push_back(parseExpression());
            }
        } while (matchToken(TokenType::Comma));
    }
    expect(TokenType::RParen, "to end the argument list");
    lastArgsSpread_ = spread;
    return args;
}

ExprPtr Parser::parsePostfix() {
    size_t st = pos_;
    ExprPtr e = parsePostfixInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parsePostfixInner() {
    size_t st__ = pos_;
    (void)st__;
    ExprPtr expr = parsePrimary();
    for (;;) {
        if (expr) noteDepth(*expr);   // (each link of a.b().c[0]... is a level: counted as it grows)
        if (check(TokenType::Dot)) {
            const Token &dot = advance();
            const Token &name = memberName("after '.'");
            auto member = at<MemberExpr>(dot);
            member->object = std::move(expr);
            member->member = name.lexeme;
            expr = std::move(member);
        } else if (check(TokenType::QuestionDot)) {
            // `a?.b` — optional chaining: guard against a null `a`.
            const Token &dot = advance();
            const Token &name = memberName("after '?.'");
            auto member = at<MemberExpr>(dot);
            member->object = std::move(expr);
            member->member = name.lexeme;
            member->optional = true;
            expr = std::move(member);
        } else if (check(TokenType::Arrow)) {
            // `p->m` — pointer member access, i.e. `(*p).m`.
            const Token &arrow = advance();
            const Token &name = memberName("after '->'");
            auto deref = at<DerefExpr>(arrow);
            deref->operand = std::move(expr);
            auto member = at<MemberExpr>(arrow);
            member->object = std::move(deref);
            member->member = name.lexeme;
            expr = std::move(member);
        } else if (check(TokenType::ColonColon)) {
            // Turbofish: `id::<int>(x)` — explicit generic arguments on a call.
            advance(); // '::'
            std::vector<TypeRef> targs = parseTypeArgs();
            const Token &lp = peek();
            auto call = at<CallExpr>(lp);
            call->typeArgs = std::move(targs);
            call->args = parseArguments();
            call->spreadLast = lastArgsSpread_;
            call->callee = std::move(expr);
            completeLocalCall(*call);
            expr = std::move(call);
        } else if (check(TokenType::LParen) && !onNewLine()) {
            // `f(args)`. A line-leading `(` (or interpolated string) begins a new
            // statement, not a call of the previous line's value.
            const Token &lp = peek();
            auto call = at<CallExpr>(lp);
            call->args = parseArguments();
            call->spreadLast = lastArgsSpread_;
            call->callee = std::move(expr);
            completeLocalCall(*call);
            expr = std::move(call);
        } else if (check(TokenType::LBracket) && !onNewLine()) {
            // `base[index]` — element access. A line-leading `[` begins a new
            // statement (an array literal), not an index of the previous line.
            const Token &lb = advance();
            auto idx = at<IndexExpr>(lb);
            idx->base = std::move(expr);
            if (!check(TokenType::DotDot) && !check(TokenType::DotDotEq)) idx->index = parseExpression();
            if (check(TokenType::DotDot) || check(TokenType::DotDotEq)) { // `a[lo..hi]`
                idx->isSlice = true;
                idx->sliceInclusive = advance().type == TokenType::DotDotEq;
                if (!check(TokenType::RBracket)) idx->sliceHi = parseExpression();
            }
            while (!idx->isSlice && matchToken(TokenType::Comma)) idx->more.push_back(parseExpression()); // m[r, c]
            expect(TokenType::RBracket, "to close the index");
            expr = std::move(idx);
        } else if (check(TokenType::Bang) && !onNewLine()) {
            // `x!` — the value of a nullable `x` (a fault when it is null).
            const Token &bang = advance();
            auto call = at<CallExpr>(bang);
            auto callee = at<NameExpr>(bang);
            callee->name = "__unwrap";
            call->callee = std::move(callee);
            call->args.push_back(std::move(expr));
            expr = std::move(call);
        } else if ((check(TokenType::PlusPlus) || check(TokenType::MinusMinus)) && !onNewLine()) {
            // A line-leading `++x` starts a new statement; it is not `prev++`.
            const Token &opTok = advance();
            auto e = at<IncDecExpr>(opTok);
            e->isIncrement = (opTok.type == TokenType::PlusPlus);
            e->isPrefix = false;
            e->target = std::move(expr);
            checkCapturedWrite(*e->target, opTok);
            expr = std::move(e);
        } else {
            return expr;
        }
    }
}

// A (possibly dotted) identifier followed by `{` that opens either an empty body
// or a `field:` initializer is a struct literal; anything else (e.g. a name that
// happens to precede a block) is not.
bool Parser::looksLikeStructLiteral() const {
    size_t i = pos_;
    if (i >= tokens_.size() || tokens_[i].type != TokenType::Identifier) return false;
    ++i;
    while (i + 1 < tokens_.size() && tokens_[i].type == TokenType::Dot &&
           tokens_[i + 1].type == TokenType::Identifier)
        i += 2;
    // Skip a balanced generic argument list `<...>` (a `>>` closes two levels).
    if (i < tokens_.size() && tokens_[i].type == TokenType::Less) {
        int depth = 0;
        while (i < tokens_.size()) {
            TokenType tt = tokens_[i].type;
            if (tt == TokenType::Less) depth += 1;
            else if (tt == TokenType::Greater) depth -= 1;
            else if (tt == TokenType::ShiftRight) depth -= 2;
            ++i;
            if (depth <= 0) break;
        }
        if (depth > 0) return false;
    }
    if (i >= tokens_.size() || tokens_[i].type != TokenType::LBrace) return false;
    size_t b = i + 1;
    if (b >= tokens_.size()) return false;
    if (tokens_[b].type == TokenType::RBrace) return true; // `Type {}`
    return b + 1 < tokens_.size() && tokens_[b].type == TokenType::Identifier &&
           tokens_[b + 1].type == TokenType::Colon; // `Type { field: ... }`
}

// At an identifier: is this `Name<Args>.member` — a static member of a generic
// class instance (`Stack<int>.of(3)`)? The arguments must look like types, so a
// comparison such as `a < b && c > d.e` is left alone.
bool Parser::looksLikeGenericStatic() const {
    size_t i = pos_;
    if (i >= tokens_.size() || tokens_[i].type != TokenType::Identifier) return false;
    ++i;
    while (i + 1 < tokens_.size() && tokens_[i].type == TokenType::Dot &&
           tokens_[i + 1].type == TokenType::Identifier)
        i += 2;
    if (i >= tokens_.size() || tokens_[i].type != TokenType::Less) return false;
    int depth = 0;
    while (i < tokens_.size()) {
        TokenType tt = tokens_[i].type;
        switch (tt) {
            case TokenType::Less: depth += 1; break;
            case TokenType::Greater: depth -= 1; break;
            case TokenType::ShiftRight: depth -= 2; break;
            case TokenType::Identifier: case TokenType::KwInt: case TokenType::KwFloat:
            case TokenType::KwBool: case TokenType::KwString: case TokenType::KwVoid:
            case TokenType::Comma: case TokenType::Dot: case TokenType::Star:
            case TokenType::LBracket: case TokenType::RBracket: case TokenType::IntLiteral:
            case TokenType::Fn: case TokenType::LParen: case TokenType::RParen: case TokenType::Arrow:
                break;
            default: return false;
        }
        ++i;
        if (depth <= 0) break;
    }
    return depth == 0 && i + 1 < tokens_.size() && tokens_[i].type == TokenType::Dot &&
           tokens_[i + 1].type == TokenType::Identifier;
}

ExprPtr Parser::parseStructLiteral() {
    const Token &t = peek();
    auto e = at<StructLiteralExpr>(t);
    e->typeName = parseQualifiedName("for a struct literal");
    if (check(TokenType::Less)) e->typeArgs = parseTypeArgs(); // `Box<int> { ... }`
    expect(TokenType::LBrace, "to open the struct literal");
    if (!check(TokenType::RBrace)) {
        do {
            StructFieldInit fi;
            const Token &name = expect(TokenType::Identifier, "as a struct field name");
            fi.name = name.lexeme;
            fi.line = name.line;
            fi.col = name.col;
            expect(TokenType::Colon, "after the struct field name");
            fi.value = parseExpression();
            e->fields.push_back(std::move(fi));
        } while (matchToken(TokenType::Comma));
    }
    expect(TokenType::RBrace, "to close the struct literal");
    return e;
}

// Lookahead from the token after `sizeof(`: does the parenthesized content spell
// a *definite* type (a primitive, or a named type with a `*`/`[N]`/dotted suffix)
// rather than an expression? A lone identifier stays an expression and is sorted
// out by the type checker, which can tell a type name from a variable.
bool Parser::looksLikeTypeArg() const {
    size_t i = pos_;
    if (i >= tokens_.size()) return false;
    TokenType t0 = tokens_[i].type;
    bool primitive = t0 == TokenType::KwInt || t0 == TokenType::KwFloat ||
                     t0 == TokenType::KwBool || t0 == TokenType::KwString ||
                     t0 == TokenType::KwVoid;
    bool named = t0 == TokenType::Identifier;
    // Built-in type names (`long`, `uint`, `byte`, `double`, …) are identifiers
    // lexically but always mean the type here.
    if (named && builtinTypeName(tokens_[i].lexeme)) { primitive = true; named = false; }
    if (!primitive && !named) return false;
    ++i;
    bool sawExtra = false;
    if (named)
        while (i + 1 < tokens_.size() && tokens_[i].type == TokenType::Dot &&
               tokens_[i + 1].type == TokenType::Identifier) { i += 2; sawExtra = true; }
    for (;;) {
        if (i < tokens_.size() && tokens_[i].type == TokenType::Star) { ++i; sawExtra = true; }
        else if (i + 2 < tokens_.size() && tokens_[i].type == TokenType::LBracket &&
                 tokens_[i + 1].type == TokenType::IntLiteral &&
                 tokens_[i + 2].type == TokenType::RBracket) { i += 3; sawExtra = true; }
        else break;
    }
    if (i >= tokens_.size() || tokens_[i].type != TokenType::RParen) return false;
    return primitive || sawExtra;
}

ExprPtr Parser::parsePrimary() {
    size_t st = pos_;
    ExprPtr e = parsePrimaryInner();
    if (e) spanFrom(*e, st);
    return e;
}
ExprPtr Parser::parsePrimaryInner() {
    size_t st__ = pos_;
    (void)st__;
    const Token &t = peek();
    switch (t.type) {
        case TokenType::CBlock: { // `%{ ... %}` inline C as an expression
            advance();
            auto e = at<CBlockExpr>(t);
            e->code = t.lexeme;
            return e;
        }
        case TokenType::Sizeof: {
            advance(); // 'sizeof'
            expect(TokenType::LParen, "after 'sizeof'");
            auto e = at<SizeofExpr>(t);
            if (looksLikeTypeArg()) {
                e->isType = true;
                e->target = parseType("in 'sizeof'");
            } else {
                e->operand = parseExpression();
            }
            expect(TokenType::RParen, "to close 'sizeof'");
            return e;
        }
        case TokenType::If: {
            auto lam = at<LambdaExpr>(t);
            lam->body.statements.push_back(parseIfValue());
            auto call = at<CallExpr>(t);
            call->callee = std::move(lam);
            return call;
        }
        case TokenType::Try: {
            // `try value catch fallback`, `try value catch (e: T) fallback`: the
            // value, or the fallback when evaluating it throws (Exception, or T).
            advance(); // 'try'
            auto lam = at<LambdaExpr>(t);
            auto st = at<TryStmt>(t);
            st->tryBlock = parseValueBranch("a 'try' value");
            if (!check(TokenType::Catch)) fail(peek(), "a 'try' used as a value needs a 'catch' with its fallback");
            while (matchToken(TokenType::Catch)) {
                CatchClause c;
                c.line = previous().line;
                c.col = previous().col;
                c.var = "__caught";
                c.type = TypeRef::named("Exception");
                if (check(TokenType::LParen) && !check(TokenType::LBrace)) {
                    advance();
                    c.var = expectName("as the caught exception's name").lexeme;
                    expect(TokenType::Colon, "after the caught exception's name");
                    c.type = parseType("for the caught exception");
                    expect(TokenType::RParen, "after the caught exception's type");
                }
                nextBlockVars_ = {c.var};
                c.block = parseValueBranch("a 'catch' fallback");
                st->catches.push_back(std::move(c));
            }
            lam->body.statements.push_back(std::move(st));
            auto call = at<CallExpr>(t);
            call->callee = std::move(lam);
            return call;
        }
        case TokenType::Type: case TokenType::Trait:
        case TokenType::Export: case TokenType::Uses: {
            advance(); // a variable named by a keyword (see atName)
            auto n = at<NameExpr>(t);
            n->name = t.lexeme;
            return n;
        }
        case TokenType::Match:
            if (atName()) {
                advance();
                auto n = at<NameExpr>(t);
                n->name = t.lexeme;
                return n;
            }
            [[fallthrough]];
        case TokenType::Switch: {
            // `match (x) { case 1: "one" default: "many" }` as a value: a lambda
            // whose body returns the chosen arm, called on the spot.
            auto lam = at<LambdaExpr>(t);
            lam->isMatch = true;
            lam->body.statements.push_back(parseSwitch(/*asExpr=*/true));
            auto call = at<CallExpr>(t);
            call->callee = std::move(lam);
            return call;
        }
        case TokenType::Fn: { // a lambda: `fn(x: T, y) => expr` / `fn(x: T) -> R { ... }`
            advance();
            auto e = at<LambdaExpr>(t);
            expect(TokenType::LParen, "to begin the lambda's parameters");
            if (!check(TokenType::RParen)) {
                do {
                    Param p;
                    if (check(TokenType::Ellipsis)) fail(peek(), "a lambda cannot have a variadic parameter");
                    p.name = expectName("as a lambda parameter name").lexeme;
                    bool typed = matchToken(TokenType::Colon);
                    p.type = typed ? parseType("for the lambda parameter")
                                   : TypeRef::prim(TypeRef::Kind::Error);
                    if (check(TokenType::Assign)) {   // `y: int = 2`, for calls by the name it is bound to
                        if (!typed) fail(peek(), "a lambda parameter with a default value needs a type: `" + p.name + ": T = ...`");
                        advance();
                        p.defaultValue = std::shared_ptr<Expr>(parseExpression().release());
                    }
                    e->params.push_back(std::move(p));
                    e->paramTyped.push_back(typed);
                } while (matchToken(TokenType::Comma));
            }
            expect(TokenType::RParen, "to end the lambda's parameters");
            nextBlockVars_.clear();
            for (const auto &p : e->params) nextBlockVars_.push_back(p.name);
            if (matchToken(TokenType::Arrow)) {
                e->hasReturnType = true;
                e->returnType = parseType("as the lambda's return type");
            }
            yieldScopes_.push_back(0); // (`yield` belongs to functions, not lambdas)
            if (matchToken(TokenType::FatArrow)) {
                e->isArrow = true;
                localVars_.emplace_back(); // its parameters
                for (const auto &v : std::exchange(nextBlockVars_, {})) declareLocal(v);
                e->exprBody = parseExpression();
                localVars_.pop_back();
            } else {
                e->body = parseBlock();
            }
            yieldScopes_.pop_back();
            return e;
        }
        case TokenType::LBracket: { // `[a, b, c]` — an array literal
            advance(); // '['
            auto e = at<ArrayLiteralExpr>(t);
            if (!check(TokenType::RBracket)) {
                do {
                    e->elements.push_back(parseExpression());
                } while (matchToken(TokenType::Comma));
            }
            expect(TokenType::RBracket, "to close the array literal");
            return e;
        }
        case TokenType::IntLiteral: {
            advance();
            auto e = at<IntLiteralExpr>(t);
            e->raw = t.lexeme;
            auto [end, ec] = std::from_chars(t.lexeme.data(), t.lexeme.data() + t.lexeme.size(), e->value);
            (void)end;
            if (ec != std::errc()) fail(t, "integer literal " + t.lexeme + " is too large (the limit is 9223372036854775807)");
            return e;
        }
        case TokenType::FloatLiteral: {
            advance();
            auto e = at<FloatLiteralExpr>(t);
            e->raw = t.lexeme;
            return e;
        }
        case TokenType::StringLiteral: {
            advance();
            auto e = at<StringLiteralExpr>(t);
            e->value = t.lexeme;
            return e;
        }
        case TokenType::True:
        case TokenType::False: {
            advance();
            auto e = at<BoolLiteralExpr>(t);
            e->value = (t.type == TokenType::True);
            return e;
        }
        case TokenType::Null: {
            advance();
            return at<NullLiteralExpr>(t);
        }
        case TokenType::Self: {
            advance();
            if (extensionSelf_) { // in an extension method, `self` is its first parameter
                auto n = at<NameExpr>(t);
                n->name = "self";
                return n;
            }
            return at<SelfExpr>(t);
        }
        case TokenType::Super: {
            advance();
            return at<SuperExpr>(t);
        }
        case TokenType::Identifier: {
            // `Type { field: value, ... }` — a struct literal. Disambiguated from
            // a plain name (and from a following block) by a short lookahead.
            if (looksLikeStructLiteral()) return parseStructLiteral();
            if (looksLikeGenericStatic()) { // `Stack<int>.of(3)`
                auto e = at<NameExpr>(t);
                e->name = parseQualifiedName("for a generic class");
                e->typeArgs = parseTypeArgs();
                return e;
            }
            advance();
            if (const std::string *full = nestedType(t.lexeme)) {
                // A type declared in the class being parsed: `Node.of(1)` is `Tree.Node.of(1)`.
                size_t dot = full->find('.');
                auto e = at<NameExpr>(t);
                e->name = full->substr(0, dot);
                ExprPtr out = std::move(e);
                while (dot != std::string::npos) {
                    size_t next = full->find('.', dot + 1);
                    auto m = at<MemberExpr>(t);
                    m->object = std::move(out);
                    m->member = full->substr(dot + 1, next == std::string::npos ? std::string::npos : next - dot - 1);
                    out = std::move(m);
                    dot = next;
                }
                return out;
            }
            for (auto s = patternNames_.rbegin(); s != patternNames_.rend(); ++s) {
                auto it = s->find(t.lexeme);
                if (it != s->end()) return patternExpr(it->second, t); // a name a tuple pattern binds, in its guard
            }
            auto e = at<NameExpr>(t);
            e->name = t.lexeme;
            for (auto s = localGenerics_.rbegin(); s != localGenerics_.rend(); ++s) {
                auto it = s->find(t.lexeme);
                if (it != s->end()) { e->name = it->second; break; } // a generic local function
            }
            if (e->name == t.lexeme) noteLocalUse(e->name);
            return e;
        }
        case TokenType::New: {
            advance();
            auto e = at<NewExpr>(t);
            e->className = parseQualifiedName("after 'new'");
            if (check(TokenType::Less)) e->typeArgs = parseTypeArgs(); // `new Box<int>(...)`
            e->args = parseArguments();
            e->spreadLast = lastArgsSpread_;
            return e;
        }
        case TokenType::LBrace: {
            // `{"a": 1, "b": 2}` — a map literal: the standard library's
            // mapOf((k, v), ...), a HashMap (`{}` takes its type from context).
            advance();
            auto call = at<CallExpr>(t);
            auto callee = at<NameExpr>(t);
            callee->name = "mapOf";
            call->callee = std::move(callee);
            while (!check(TokenType::RBrace)) {
                const Token &kt = peek();
                auto pair = at<NewExpr>(kt);
                pair->className = "Pair";
                pair->args.push_back(parseExpression());
                expect(TokenType::Colon, "after a map literal's key");
                pair->args.push_back(parseExpression());
                call->args.push_back(std::move(pair));
                if (!matchToken(TokenType::Comma)) break;
            }
            expect(TokenType::RBrace, "to close the map literal");
            return call;
        }
        case TokenType::LParen: {
            advance();
            if (check(TokenType::RParen) && pos_ >= 2) genericCallHint(pos_ - 2);
            ExprPtr inner = parseExpression();
            // `(a, b)` .. `(a, b, c, d)`: a tuple, built as the standard library's Pair / Triple / Quad.
            if (check(TokenType::Comma)) {
                auto tuple = at<NewExpr>(t);
                tuple->args.push_back(std::move(inner));
                while (matchToken(TokenType::Comma)) tuple->args.push_back(parseExpression());
                if (tuple->args.size() > 4) fail(t, "a tuple has 2 to 4 elements");
                size_t n = tuple->args.size();
                tuple->className = n == 2 ? "Pair" : n == 3 ? "Triple" : "Quad";
                expect(TokenType::RParen, "to close the tuple");
                return tuple;
            }
            expect(TokenType::RParen, "to close the parenthesized expression");
            return inner;
        }
        // Primitive casts: int(...), float(...), bool(...), string(...).
        case TokenType::KwInt:
        case TokenType::KwFloat:
        case TokenType::KwBool:
        case TokenType::KwString: {
            size_t start = pos_;
            TypeRef target = parseType("for the cast");
            if (!check(TokenType::LParen)) genericCallHint(start);
            expect(TokenType::LParen, "after the cast type");
            auto e = at<CastExpr>(t);
            e->target = target;
            e->operand = parseExpression();
            expect(TokenType::RParen, "to close the cast");
            return e;
        }
        default:
            fail(t, std::string("expected an expression, but found ") +
                        tokenTypeName(t.type));
    }
}

} // namespace grav
