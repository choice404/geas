// The arms of a match and a select in the name index, see navbuilder.hpp.
// A pattern has no span, so its tokens are read between the end of the arm
// before it and its arrow: a name that spells a variant lands on the
// variant, a name the pattern binds becomes a local of the arm's scope
#include "navbuilder.hpp"
#include "overloaded.hpp"
#include "vocabularydocs.hpp"

namespace geas::nav {

namespace {

// The arrow of an arm from a token on, outside every bracket and before the
// brace closing the arms, -1 when the arm has none
int arrowOf(const TokenView& view, int from) {
    int depth = 0;
    for (int i = from; i >= 0 && i < view.count(); ++i) {
        const TokenKind kind = view.kind(i);
        if (depth == 0 && kind == TokenKind::Arrow) {
            return i;
        }
        if (depth == 0 && kind == TokenKind::RBrace) {
            return -1;
        }
        const bool opens = kind == TokenKind::LParen || kind == TokenKind::LBracket ||
                           kind == TokenKind::LBrace;
        const bool closes = kind == TokenKind::RParen || kind == TokenKind::RBracket ||
                            kind == TokenKind::RBrace;
        depth += opens ? 1 : closes ? -1 : 0;
    }
    return -1;
}

// The brace opening the arms of a match or select at or after offset
int armsOpen(const TokenView& view, std::int64_t offset) {
    for (int i = view.firstAtOrAfter(offset); i < view.count(); ++i) {
        if (view.kind(i) == TokenKind::LBrace) {
            return i;
        }
    }
    return -1;
}

}  // namespace

void Builder::collectBinds(PatternId pattern,
                           std::unordered_map<std::string, PatternId>& binds) const {
    if (pattern.index < 0 || static_cast<std::size_t>(pattern.index) >= ast_.patterns.size()) {
        return;
    }
    std::visit(Overloaded{
                   [&](const BindPattern& p) { binds.emplace(p.name, pattern); },
                   [&](const VariantPattern& p) {
                       for (const PatternId field : p.fields) {
                           collectBinds(field, binds);
                       }
                   },
                   [&](const WrapPattern& p) { collectBinds(p.inner, binds); },
                   [](const auto&) {},
               },
               ast_.pattern(pattern));
}

// The tokens [lo, hi) of one pattern into the scope on top
void Builder::bindPattern(PatternId pattern, int lo, int hi) {
    std::unordered_map<std::string, PatternId> binds;
    collectBinds(pattern, binds);
    for (int i = lo; i < hi; ++i) {
        if (view_.kind(i) != TokenKind::Ident) {
            continue;
        }
        const std::string name{view_.text(i)};
        const auto global = globals_.find(name);
        const bool isVariant =
            global != globals_.end() && global->second >= 0 &&
            index_.decls[static_cast<std::size_t>(global->second)].kind == DeclKind::Variant;
        if (isVariant) {
            claimToken(i, global->second);
            continue;
        }
        const auto bound = binds.find(name);
        if (bound == binds.end()) {
            claimToken(i, -1, builtinDoc(name) != nullptr ? name : std::string{});
            continue;
        }
        const std::vector<TyId>* types =
            typing_.tables != nullptr ? &typing_.tables->patternTypes : nullptr;
        const auto slot = static_cast<std::size_t>(bound->second.index);
        const bool hasType = types != nullptr && slot < types->size();
        const std::string type = hasType ? typeText((*types)[slot]) : std::string{};
        const int id = declareLocal(i, type.empty() ? name : name + ": " + type, i);
        if (id >= 0) {
            index_.decls[static_cast<std::size_t>(id)].detail = "bound by a pattern";
        }
    }
}

// Walks an arm's body and answers the token after it
int Builder::walkArmBody(const ArmBody& body, int arrow) {
    if (const auto* block = std::get_if<BlockId>(&body)) {
        walkBlock(*block);
        return view_.kind(arrow + 1) == TokenKind::LBrace ? view_.closerOf(arrow + 1) + 1
                                                          : arrow + 1;
    }
    const ExprId expr = std::get<ExprId>(body);
    walkExpr(expr);
    return view_.firstAtOrAfter(ast_.expr(expr).hi);
}

void Builder::walkMatch(const Expr&, const MatchExpr& match) {
    walkExpr(match.scrutinee);
    const int open = armsOpen(view_, ast_.expr(match.scrutinee).hi);
    int cursor = open < 0 ? -1 : open + 1;
    for (const MatchArm& arm : match.arms) {
        const int arrow = cursor < 0 ? -1 : arrowOf(view_, cursor);
        scopes_.emplace_back();
        if (arrow >= 0) {
            bindPattern(arm.pattern, cursor, arrow);
        }
        const int end = walkArmBody(arm.body, arrow);
        scopes_.pop_back();
        cursor = arrow < 0 ? -1 : end;
    }
}

void Builder::walkSelect(const Expr& expr, const SelectExpr& select) {
    const int open = armsOpen(view_, expr.lo);
    int cursor = open < 0 ? -1 : open + 1;
    for (const SelectArm& arm : select.arms) {
        const int arrow = cursor < 0 ? -1 : arrowOf(view_, cursor);
        scopes_.emplace_back();
        const auto* awaited = std::get_if<AwaitArm>(&arm);
        if (awaited != nullptr && arrow >= 0 && view_.kind(cursor) == TokenKind::KwAwait) {
            claimSignal(cursor + 1, awaited->signal);
            if (awaited->binding) {
                bindPattern(*awaited->binding, cursor + 3, arrow);
            }
        } else if (awaited == nullptr && arrow >= 0) {
            claimToken(cursor, -1, "timeout");
        }
        const ArmBody& body = awaited != nullptr ? awaited->body : std::get<TimeoutArm>(arm).body;
        const int end = walkArmBody(body, arrow);
        scopes_.pop_back();
        cursor = arrow < 0 ? -1 : end;
    }
}

}  // namespace geas::nav
