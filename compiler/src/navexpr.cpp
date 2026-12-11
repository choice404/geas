// The expressions of the name index: calls and their labels, member reads,
// record literals, and the arms of a match or a select with the names their
// patterns bind, see navbuilder.hpp. A member read lands by the type the
// checker gave its base, so a read whose base never got a type stays
// unresolved rather than guessed
#include "navbuilder.hpp"
#include "overloaded.hpp"
#include "vocabularydocs.hpp"

namespace geas::nav {

namespace {

constexpr std::string_view storeName = "Store";
constexpr std::string_view processName = "Process";

std::string_view wrapWord(WrapKind kind) {
    switch (kind) {
        case WrapKind::Some: return "Some";
        case WrapKind::Ok: return "Ok";
        case WrapKind::Err: return "Err";
        case WrapKind::Mut: return "mut";
    }
    return {};
}

const Identifier* identOf(const Expr& expr) {
    return std::get_if<Identifier>(&expr.kind);
}

}  // namespace

void Builder::walkExpr(ExprId id) {
    if (id.index < 0 || static_cast<std::size_t>(id.index) >= ast_.exprs.size()) {
        return;
    }
    walkExprKind(ast_.expr(id));
}

void Builder::walkExprKind(const Expr& expr) {
    const auto each = [&](const std::vector<ExprId>& items) {
        for (const ExprId item : items) {
            walkExpr(item);
        }
    };
    const auto args = [&](const std::vector<Argument>& list) {
        for (const Argument& arg : list) {
            walkExpr(arg.value);
        }
    };
    std::visit(Overloaded{
                   [&](const Identifier& e) { walkIdent(expr, e); },
                   [&](const UnaryExpr& e) { walkExpr(e.operand); },
                   [&](const BinaryExpr& e) { each({e.lhs, e.rhs}); },
                   [&](const CallExpr& e) { walkCall(expr, e); },
                   [&](const IndexExpr& e) { each({e.base, e.index}); },
                   [&](const MemberExpr& e) { walkMember(expr, e); },
                   [&](const QuestionExpr& e) { walkExpr(e.operand); },
                   [&](const TupleExpr& e) { each(e.elements); },
                   [&](const ListExpr& e) { each(e.elements); },
                   [&](const RecordLiteral& e) { walkRecordLiteral(expr, e); },
                   [&](const MatchExpr& e) { walkMatch(expr, e); },
                   [&](const SelectExpr& e) { walkSelect(expr, e); },
                   [&](const WrapExpr& e) {
                       claimToken(view_.startingAt(expr.lo), -1, std::string{wrapWord(e.kind)});
                       walkExpr(e.inner);
                   },
                   [&](const NoneExpr&) { claimToken(view_.startingAt(expr.lo), -1, "None"); },
                   [&](const GenericNewExpr& e) { args(e.args); },
                   [&](const AwaitExpr& e) {
                       claimSignal(view_.startingAt(expr.lo) + 1, e.signal);
                   },
                   [](const auto&) {},
               },
               expr.kind);
}

// The signal an await names, a member of the contract being walked
void Builder::claimSignal(int token, const std::string& signal) {
    const auto members = members_.find(contract_);
    const bool isMember = members != members_.end() && members->second.contains(signal);
    claimToken(token, isMember ? members->second.at(signal) : -1);
}

// A call: a Store call reads its later arguments against the schema its
// first names, and every labelled argument lands on what the label names
void Builder::walkCall(const Expr&, const CallExpr& call) {
    walkExpr(call.callee);
    const Expr& callee = ast_.expr(call.callee);
    const auto* member = std::get_if<MemberExpr>(&callee.kind);
    const Identifier* base = member != nullptr ? identOf(ast_.expr(member->base)) : nullptr;
    const bool isStore = base != nullptr && base->name == storeName && lookupLocal(storeName) < 0;
    const std::string saved = storeSchema_;
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        walkExpr(call.args[i].value);
        const Identifier* schema = identOf(ast_.expr(call.args[i].value));
        if (isStore && i == 0 && schema != nullptr) {
            storeSchema_ = schema->name;
        }
    }
    storeSchema_ = saved;
    walkLabels(call, calleeDecl(call));
}

// The declaration the callee's name token landed on; for Contract.sign the
// contract, whose vows its labels name
int Builder::calleeDecl(const CallExpr& call) const {
    const Expr& callee = ast_.expr(call.callee);
    const auto* member = std::get_if<MemberExpr>(&callee.kind);
    const Identifier* base = member != nullptr ? identOf(ast_.expr(member->base)) : nullptr;
    if (base != nullptr && member->name == "sign" && contracts_.contains(base->name) &&
        lookupLocal(base->name) < 0) {
        return globals_.at(base->name);
    }
    const int token = member != nullptr ? view_.lastBefore(callee.hi) : view_.startingAt(callee.lo);
    if (token < 0) {
        return -1;
    }
    const auto found = claimed_.find(view_.tokens()[static_cast<std::size_t>(token)].lo);
    return found == claimed_.end() ? -1 : found->second;
}

void Builder::walkLabels(const CallExpr& call, int target) {
    for (const Argument& arg : call.args) {
        if (!arg.label) {
            continue;
        }
        const int colon = view_.lastBefore(ast_.expr(arg.value).lo);
        if (view_.kind(colon) != TokenKind::Colon || view_.text(colon - 1) != *arg.label) {
            continue;
        }
        int landed = -1;
        if (target >= 0) {
            const nav::Decl& decl = index_.decls[static_cast<std::size_t>(target)];
            for (const int param : decl.params) {
                landed = param >= 0 && index_.decls[static_cast<std::size_t>(param)].name ==
                                           *arg.label ? param : landed;
            }
            const auto contract = contracts_.find(decl.name);
            if (decl.kind == DeclKind::Contract && contract != contracts_.end()) {
                const NameTable& vows = members_.at(contract->second);
                landed = vows.contains(*arg.label) ? vows.at(*arg.label) : -1;
            }
        }
        claimToken(colon - 1, landed);
    }
}

void Builder::walkMember(const Expr& expr, const MemberExpr& member) {
    walkExpr(member.base);
    const int token = view_.lastBefore(expr.hi);
    if (token < 0 || view_.text(token) != member.name) {
        return;
    }
    std::string builtin;
    const int target = memberTarget(member, builtin);
    claimToken(token, target, builtin);
}

// What base.name lands on: a Store or Process operation, a vow of the
// parked version, a contract's own method, a member of a signed instance,
// or a field of a record
int Builder::memberTarget(const MemberExpr& member, std::string& builtin) const {
    const Identifier* base = identOf(ast_.expr(member.base));
    const bool isBare = base != nullptr && lookupLocal(base->name) < 0;
    if (isBare && (base->name == storeName || base->name == processName)) {
        const std::string dotted = base->name + "." + member.name;
        builtin = builtinDoc(dotted) != nullptr ? dotted : std::string{};
        return -1;
    }
    const auto own = members_.find(contract_);
    if (isBare && isInAmends_ && base->name == "prior" && own != members_.end()) {
        return own->second.contains(member.name) ? own->second.at(member.name) : -1;
    }
    if (isBare && contracts_.contains(base->name)) {
        builtin = member.name == "sign" || member.name == "resume" ? member.name : "";
        return -1;
    }
    const TyId type = exprType(member.base);
    if (typing_.types == nullptr || !type.isSet()) {
        return -1;
    }
    const TyNode& node = typing_.types->node(type);
    const auto contract = contracts_.find(node.name);
    if (node.kind == TyKind::Contract && contract != contracts_.end()) {
        const NameTable& members = members_.at(contract->second);
        if (members.contains(member.name)) {
            return members.at(member.name);
        }
        builtin = builtinDoc(member.name) != nullptr ? member.name : "";
        return -1;
    }
    const auto fields = fields_.find(node.name);
    if (node.kind == TyKind::Named && fields != fields_.end() &&
        fields->second.contains(member.name)) {
        return fields->second.at(member.name);
    }
    // A field of a record the compiler brings in, PartialResult
    builtin = node.kind == TyKind::Named && builtinDoc(node.name) != nullptr ? node.name : "";
    return -1;
}

void Builder::walkRecordLiteral(const Expr& expr, const RecordLiteral& literal) {
    const int token = view_.startingAt(expr.lo);
    if (token >= 0 && view_.text(token) == literal.name) {
        const auto global = globals_.find(literal.name);
        claimToken(token, global == globals_.end() ? -1 : global->second);
    }
    const auto fields = fields_.find(literal.name);
    for (const FieldInit& init : literal.fields) {
        const int colon = view_.lastBefore(ast_.expr(init.value).lo);
        if (view_.kind(colon) == TokenKind::Colon && view_.text(colon - 1) == init.name) {
            const bool hasField = fields != fields_.end() && fields->second.contains(init.name);
            claimToken(colon - 1, hasField ? fields->second.at(init.name) : -1);
        }
        walkExpr(init.value);
    }
}

}  // namespace geas::nav
