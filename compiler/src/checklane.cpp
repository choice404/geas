// The lanes of a together. A branch block runs as a lane of its own beside
// the together's other statements: its lets stay inside it, it may read
// what was bound before the together, and it runs calls of the contract's
// own pledges in sequence, clauses, and every form of control flow that
// stays inside it. It never waits, so await, select, sleep, and a nested
// together are refused, and it ends at its closing brace, so return and a
// break or continue that would leave it are refused too. Siblings run side
// by side, so a lane neither reads a name a sibling binds nor assigns a name
// bound outside it, two lanes never call one pledge, and the pledges of one
// transactional subcontract stay in one lane. let NAME = branch binds the
// block's final expression once the together ends
#include "checker.hpp"

namespace geas {

namespace {

// The name a let or a bound lane binds, empty for any other statement
std::string boundName(const Stmt& statement) {
    if (const auto* binding = std::get_if<LetStmt>(&statement)) {
        return binding->name;
    }
    if (const auto* lane = std::get_if<LaneStmt>(&statement)) {
        return lane->name.value_or("");
    }
    return "";
}

}  // namespace

// Opens the fork scope of a together that holds a lane, every statement in
// it a lane of its own
void Checker::beginFork(const TogetherStmt& together) {
    ForkScope fork;
    const std::vector<StmtId>& statements = ast_.block(together.body).stmts;
    for (std::size_t i = 0; i < statements.size(); ++i) {
        const std::string name = boundName(ast_.stmt(statements[i]));
        if (!name.empty()) {
            fork.boundNames.insert_or_assign(name, i);
        }
    }
    fork_ = std::move(fork);
}

void Checker::checkLane(const LaneStmt& lane) {
    const bool wasInLane = isInLane_;
    const std::size_t savedFloor = laneScopeFloor_;
    const int savedLoopDepth = laneLoopDepth_;
    const std::int64_t savedLo = laneLo_;
    const std::int64_t savedHi = laneHi_;
    isInLane_ = true;
    laneScopeFloor_ = scopes_.size();
    laneLoopDepth_ = loopDepth_;
    laneLo_ = lane.lo;
    laneHi_ = lane.hi;
    const TyId value = laneValue(lane.body);
    isInLane_ = wasInLane;
    laneScopeFloor_ = savedFloor;
    laneLoopDepth_ = savedLoopDepth;
    laneLo_ = savedLo;
    laneHi_ = savedHi;
    if (lane.name) {
        bindLane(lane, value);
    }
}

// The lane's value, its final expression statement's, Unit when it ends
// any other way
TyId Checker::laneValue(BlockId body) {
    const std::vector<StmtId>& statements = ast_.block(body).stmts;
    pushScope();
    TyId value = scalar(TyKind::Unit);
    for (std::size_t i = 0; i < statements.size(); ++i) {
        const auto* last = std::get_if<ExprStmt>(&ast_.stmt(statements[i]));
        if (i + 1 == statements.size() && last != nullptr) {
            value = inferExpr(last->expr, TyId{});
        } else {
            checkStmt(statements[i]);
        }
    }
    popScope();
    return value;
}

// The bound name lands in the scope around the together, held back until
// the together ends the way a bound single call is
void Checker::bindLane(const LaneStmt& lane, TyId value) {
    TyId type = value;
    if (hasContractType(value)) {
        emit(lane.lo, lane.hi, "a branch value cannot hold a contract instance, even inside a "
                               "composite; signing another contract and holding its instance in "
                               "a course is not allowed");
        type = unknown();
    } else if (hasPledgeType(value)) {
        emit(lane.lo, lane.hi, "a branch value cannot hold a pledge value, even inside a "
                               "composite; every course local rides the park row, which has no "
                               "encoding for one");
        type = unknown();
    }
    declare(*lane.name, type, lane.isMutable);
    scopes_.back().at(*lane.name).isPendingTogether = true;
}

// The position in the scope stack of the scope a name resolves in
std::optional<std::size_t> Checker::scopeOf(std::string_view name) const {
    const std::string key{name};
    for (std::size_t i = scopes_.size(); i > 0; --i) {
        if (scopes_[i - 1].contains(key)) {
            return i - 1;
        }
    }
    return std::nullopt;
}

// Whether a name resolves to a binding the current lane made
bool Checker::isLaneLocal(std::string_view name) const {
    const std::optional<std::size_t> scope = scopeOf(name);
    return scope && *scope >= laneScopeFloor_;
}

// A name a sibling statement of the same together binds, refused whether or
// not a binding of that name stood before the together
bool Checker::refuseSiblingRead(const Expr& expr, const std::string& name) {
    if (!isInLane_ || !fork_ || isLaneLocal(name)) {
        return false;
    }
    const auto found = fork_->boundNames.find(name);
    if (found == fork_->boundNames.end() || found->second == fork_->lane) {
        return false;
    }
    emitAt(expr, "a branch cannot read " + quoted(name) + ", which a sibling statement of the "
                 "same together binds; the siblings run side by side, so read it after the "
                 "together");
    return true;
}

// An assignment whose root names a binding made outside the lane
void Checker::refuseLaneAssign(ExprId target) {
    ExprId root = target;
    while (true) {
        const ExprKind& kind = ast_.expr(root).kind;
        if (const auto* index = std::get_if<IndexExpr>(&kind)) {
            root = index->base;
        } else if (const auto* member = std::get_if<MemberExpr>(&kind)) {
            root = member->base;
        } else {
            break;
        }
    }
    const auto* name = std::get_if<Identifier>(&ast_.expr(root).kind);
    if (name == nullptr || !scopeOf(name->name) || isLaneLocal(name->name)) {
        return;
    }
    emitAt(ast_.expr(target), "a branch cannot assign " + quoted(name->name) + ", which is "
                              "bound outside it; bind the branch's value with 'let NAME = "
                              "branch' and assign it after the together");
}

// A statement with no span of its own lands on the branch word
void Checker::refuseInLane(std::string_view word) {
    if (word == "together") {
        emit(laneLo_, laneHi_, "a together cannot appear in a branch; make its calls sibling "
                               "statements of the outer together");
        return;
    }
    if (word == "return") {
        emit(laneLo_, laneHi_, "'return' cannot appear in a branch; a branch ends at its closing "
                               "brace, and a '?' that fires ends only its own branch");
        return;
    }
    emit(laneLo_, laneHi_, quoted(word) + " cannot leave a branch; a branch ends at its closing "
                           "brace, so only a loop inside it can be left early");
}

// await, select, and sleep, none of which a lane waits on
void Checker::refuseLaneWait(std::int64_t lo, std::int64_t hi, std::string_view word) {
    if (!isInLane_) {
        return;
    }
    emit(lo, hi, quoted(word) + " cannot appear in a branch; a branch runs its calls through "
                 "without waiting, so " + std::string{word} + " before or after the together");
}

// One pledge called from two statements of a fork, or two pledges of one
// transactional subcontract
void Checker::noteLanePledge(const Expr& expr, const std::string& name,
                             const PledgeDecl& pledge) {
    if (!fork_) {
        return;
    }
    const auto [called, isFirst] = fork_->pledges.try_emplace(&pledge, fork_->lane);
    if (!isFirst && called->second != fork_->lane) {
        emitAt(expr, "pledge " + quoted(name) + " is called in two branches of one together; a "
                     "pledge runs in one branch at a time, so call it from one branch");
        return;
    }
    const MemberEntry* entry = resolved_.reachableOfKind(contract_, name, MemberKind::Pledge);
    const SubcontractDecl* owner = entry == nullptr ? nullptr : entry->owner;
    if (owner == nullptr || !owner->isTransactional) {
        return;
    }
    const auto [held, isFirstHeld] = fork_->transactions.try_emplace(owner, fork_->lane);
    if (!isFirstHeld && held->second != fork_->lane) {
        const std::string label = owner->name ? "subcontract " + quoted(*owner->name)
                                              : std::string{"an unnamed subcontract"};
        emitAt(expr, "pledge " + quoted(name) + " belongs to transactional " + label + ", whose "
                     "pledges another branch of this together calls; a transaction runs in one "
                     "branch, so call its pledges from one branch");
    }
}

}  // namespace geas
