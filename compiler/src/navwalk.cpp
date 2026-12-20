// The bodies of the name index: statements, blocks, and the scopes of
// locals, mirroring the checker's, see navbuilder.hpp. A let's value is
// walked before its name is declared, so the value reads the binding it
// shadows, the way the checker reads it
#include "navbuilder.hpp"
#include "overloaded.hpp"
#include "vocabularydocs.hpp"

namespace geas::nav {

namespace {

// How far back from a value a let or for keyword is looked for
constexpr int keywordReach = 64;

// The keyword of the given kind nearest before an offset, -1 past the reach
int keywordBefore(const TokenView& view, std::int64_t offset, TokenKind keyword) {
    const int last = view.lastBefore(offset);
    for (int i = last; i >= 0 && i > last - keywordReach; --i) {
        if (view.kind(i) == keyword) {
            return i;
        }
    }
    return -1;
}

}  // namespace

TyId Builder::exprType(ExprId id) const {
    if (typing_.tables == nullptr || id.index < 0) {
        return TyId{};
    }
    const auto index = static_cast<std::size_t>(id.index);
    return index < typing_.tables->exprTypes.size() ? typing_.tables->exprTypes[index] : TyId{};
}

// The type as the source spells it, empty when the checker left it unknown
std::string Builder::typeText(TyId type) const {
    if (typing_.types == nullptr || !type.isSet() ||
        typing_.types->node(type).kind == TyKind::Unknown) {
        return {};
    }
    return typing_.types->render(type);
}

void Builder::walkContract(const ContractDecl& contract) {
    contract_ = &contract;
    for (const Member& member : contract.members) {
        walkContractMember(member);
    }
    contract_ = nullptr;
}

void Builder::walkContractMember(const Member& member) {
    const auto callable = [&](const auto& decl, std::optional<BlockId> body) {
        const auto found = declOf_.find(&decl);
        walkCallable(found == declOf_.end() ? -1 : found->second, body);
    };
    std::visit(Overloaded{
                   [&](const VowDecl& d) {
                       if (d.init) {
                           scopes_.assign(1, {});
                           walkExpr(*d.init);
                       }
                   },
                   [&](const PledgeDecl& d) { callable(d, d.body); },
                   [&](const ClauseDecl& d) { callable(d, d.body); },
                   [&](const RemedyDecl& d) { callable(d, d.body); },
                   [&](const CourseDecl& d) { walkCallable(-1, d.body); },
                   [&](const SubcontractDecl& d) {
                       for (const SubMember& item : d.members) {
                           if (const auto* pledge = std::get_if<PledgeDecl>(&item)) {
                               callable(*pledge, pledge->body);
                           }
                       }
                   },
                   [&](const AmendsDecl& d) { walkAmends(d); },
                   [](const auto&) {},
               },
               member);
}

// The vow values of an amends block, where prior reads the parked version
void Builder::walkAmends(const AmendsDecl& amends) {
    isInAmends_ = true;
    for (const AmendItem& item : amends.items) {
        if (const auto* vow = std::get_if<AmendVow>(&item)) {
            scopes_.assign(1, {});
            walkExpr(vow->value);
        }
    }
    isInAmends_ = false;
}

// One body, its parameters in a scope of their own around the block
void Builder::walkCallable(int decl, std::optional<BlockId> body) {
    if (!body) {
        return;
    }
    scopes_.assign(1, {});
    if (decl >= 0) {
        for (const int param : index_.decls[static_cast<std::size_t>(decl)].params) {
            if (param >= 0) {
                scopes_.back()[index_.decls[static_cast<std::size_t>(param)].name] = param;
            }
        }
    }
    walkBlock(*body);
    scopes_.clear();
}

void Builder::walkBlock(BlockId id) {
    scopes_.emplace_back();
    for (const StmtId statement : ast_.block(id).stmts) {
        walkStmt(statement);
    }
    scopes_.pop_back();
}

void Builder::walkStmt(StmtId id) {
    std::visit(Overloaded{
                   [&](const LetStmt& s) { walkLet(s); },
                   [&](const AssignStmt& s) {
                       walkExpr(s.target);
                       walkExpr(s.value);
                   },
                   [&](const ReturnStmt& s) {
                       if (s.value) {
                           walkExpr(*s.value);
                       }
                   },
                   [&](const IfStmt& s) {
                       walkExpr(s.condition);
                       walkBlock(s.thenBlock);
                       if (s.elseBlock) {
                           walkBlock(*s.elseBlock);
                       }
                   },
                   [&](const WhileStmt& s) {
                       walkExpr(s.condition);
                       walkBlock(s.body);
                   },
                   [&](const ForStmt& s) { walkFor(s); },
                   [&](const ExprStmt& s) { walkExpr(s.expr); },
                   [&](const SleepStmt& s) { walkExpr(s.duration); },
                   [&](const TogetherStmt& s) {
                       // A together group binds into the scope around it
                       for (const StmtId inner : ast_.block(s.body).stmts) {
                           walkStmt(inner);
                       }
                   },
                   [&](const LaneStmt& s) { walkLane(s); },
                   [](const auto&) {},
               },
               ast_.stmt(id));
}

void Builder::walkLet(const LetStmt& let) {
    walkExpr(let.value);
    const int keyword = keywordBefore(view_, ast_.expr(let.value).lo, TokenKind::KwLet);
    if (keyword < 0) {
        return;
    }
    const int name = view_.kind(keyword + 1) == TokenKind::KwMut ? keyword + 2 : keyword + 1;
    std::string signature = let.isMutable ? "let mut " + let.name : "let " + let.name;
    std::string type = view_.kind(name + 1) == TokenKind::Colon
                           ? view_.join(name + 2, view_.skipType(name + 2))
                           : typeText(exprType(let.value));
    if (!type.empty()) {
        signature.append(": ").append(type);
    }
    if (view_.text(name) == let.name) {
        declareLocal(name, std::move(signature), keyword);
    }
}

// A lane's block is a scope of its own; a bound lane's name lands in the
// scope around the together once the block is walked, typed by the block's
// final expression
void Builder::walkLane(const LaneStmt& lane) {
    walkBlock(lane.body);
    if (!lane.name) {
        return;
    }
    const int keyword = keywordBefore(view_, lane.lo, TokenKind::KwLet);
    if (keyword < 0) {
        return;
    }
    const int name = view_.kind(keyword + 1) == TokenKind::KwMut ? keyword + 2 : keyword + 1;
    std::string signature = lane.isMutable ? "let mut " + *lane.name : "let " + *lane.name;
    const std::vector<StmtId>& statements = ast_.block(lane.body).stmts;
    const auto* last =
        statements.empty() ? nullptr : std::get_if<ExprStmt>(&ast_.stmt(statements.back()));
    const std::string type = last == nullptr ? std::string{"Unit"} : typeText(exprType(last->expr));
    if (!type.empty()) {
        signature.append(": ").append(type);
    }
    if (view_.text(name) == *lane.name) {
        declareLocal(name, std::move(signature), keyword);
    }
}

void Builder::walkFor(const ForStmt& loop) {
    walkExpr(loop.iterable);
    const int keyword = keywordBefore(view_, ast_.expr(loop.iterable).lo, TokenKind::KwFor);
    scopes_.emplace_back();
    if (keyword >= 0 && view_.text(keyword + 1) == loop.variable) {
        std::string signature = "for " + loop.variable;
        const TyId iterable = exprType(loop.iterable);
        const bool hasElement = typing_.types != nullptr && iterable.isSet() &&
                                !typing_.types->node(iterable).args.empty();
        const std::string type =
            hasElement ? typeText(typing_.types->node(iterable).args[0]) : std::string{};
        signature.append(type.empty() ? "" : ": " + type);
        declareLocal(keyword + 1, std::move(signature), keyword);
    }
    walkBlock(loop.body);
    scopes_.pop_back();
}

int Builder::declareLocal(int nameToken, std::string signature, int anchor) {
    if (nameToken < 0 || view_.kind(nameToken) != TokenKind::Ident) {
        return -1;
    }
    const std::string_view name = view_.text(nameToken);
    const int id = addDecl(DeclKind::Local, name, nameToken, std::move(signature), {}, anchor);
    if (scopes_.empty()) {
        scopes_.emplace_back();
    }
    scopes_.back()[std::string{name}] = id;
    return id;
}

int Builder::lookupLocal(std::string_view name) const {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        const auto found = scope->find(std::string{name});
        if (found != scope->end()) {
            return found->second;
        }
    }
    return -1;
}

// A bare name: a local, a column inside a Store call, a member of the
// contract, a global, then a builtin word, the order the checker reads it
void Builder::walkIdent(const Expr& expr, const Identifier& ident) {
    const int token = view_.startingAt(expr.lo);
    if (token < 0 || ident.name.empty()) {
        return;
    }
    if (const int local = lookupLocal(ident.name); local >= 0) {
        return claimToken(token, local);
    }
    const auto columns = fields_.find(storeSchema_);
    if (!storeSchema_.empty() && columns != fields_.end() && columns->second.contains(ident.name)) {
        return claimToken(token, columns->second.at(ident.name));
    }
    const auto members = contract_ != nullptr ? members_.find(contract_) : members_.end();
    if (members != members_.end() && members->second.contains(ident.name)) {
        return claimToken(token, members->second.at(ident.name));
    }
    if (const auto global = globals_.find(ident.name); global != globals_.end()) {
        return claimToken(token, global->second);
    }
    const bool isBuiltin = builtinDoc(ident.name) != nullptr;
    claimToken(token, -1, isBuiltin ? ident.name : std::string{});
}

}  // namespace geas::nav
