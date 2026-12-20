// The lanes of a fork. A together with a branch in it lowers to one fork
// step and one lane per statement, a single call statement a lane of one
// step. Each lane's instructions go to a list of their own that ends in a
// return, its steps numbered after the fork's in lane order. The lanes run
// side by side; once every one has ended, the bound names take the values
// their lanes left, in statement order
#include "coursebuilder.hpp"

#include <tuple>

namespace geas {

namespace {

// The name a lane binds and whether it is mutable, nothing when it binds none
std::optional<std::pair<std::string, bool>> laneBinding(const Stmt& statement) {
    if (const auto* lane = std::get_if<LaneStmt>(&statement)) {
        if (lane->name) {
            return std::pair{*lane->name, lane->isMutable};
        }
        return std::nullopt;
    }
    if (const auto* binding = std::get_if<LetStmt>(&statement)) {
        return std::pair{binding->name, binding->isMutable};
    }
    return std::nullopt;
}

}  // namespace

void CourseBuilder::lowerFork(const TogetherStmt& together) {
    const std::uint32_t number = newStep(CourseStepKind::Fork);
    const auto& statements = source_.block(together.body).stmts;
    spanFork(number, statements.front());
    std::vector<std::tuple<std::string, bool, CourseSlotId>> bindings;
    for (const StmtId statement : statements) {
        step(number).lanes.push_back(static_cast<std::uint32_t>(course_.lanes.size()));
        CourseLane lane = lowerLane(statement);
        if (const auto binding = laneBinding(source_.stmt(statement))) {
            bindings.emplace_back(binding->first, binding->second, lane.value);
        }
        course_.lanes.push_back(std::move(lane));
    }
    emit(CourseResume{number});
    for (const auto& [name, isMutable, value] : bindings) {
        const TyId type = course_.slots[static_cast<std::size_t>(value.index)].type;
        const CourseSlotId slot = bindLocal(name, type, isMutable);
        emit(CourseStore{slot, slotValue(value)});
    }
}

// A fork reads in geas doc at its first statement, a branch word or a call
void CourseBuilder::spanFork(std::uint32_t number, StmtId first) {
    const Stmt& node = source_.stmt(first);
    if (const auto* lane = std::get_if<LaneStmt>(&node)) {
        step(number).lo = lane->lo;
        step(number).hi = lane->hi;
    } else if (const auto* binding = std::get_if<LetStmt>(&node)) {
        spanStep(number, binding->value);
    } else if (const auto* expression = std::get_if<ExprStmt>(&node)) {
        spanStep(number, expression->expr);
    }
}

// One lane, lowered into its own list with a scope of its own
CourseLane CourseBuilder::lowerLane(StmtId statement) {
    CourseLane lane;
    std::vector<CourseInstruction>* const outer = sink_;
    sink_ = &lane.instructions;
    const std::uint32_t first = static_cast<std::uint32_t>(course_.steps.size() + 1);
    const Stmt& node = source_.stmt(statement);
    const bool isBound = laneBinding(node).has_value();
    scopes_.emplace_back();
    if (const auto* branch = std::get_if<LaneStmt>(&node)) {
        lane.value = lowerLaneValue(source_.block(branch->body).stmts, isBound);
    } else if (const auto* binding = std::get_if<LetStmt>(&node)) {
        const ExprId value = lowerExpression(binding->value);
        lane.value = addSlot(typeOf(binding->value), CourseSlotKind::Temporary);
        emit(CourseStore{lane.value, value});
    } else {
        lowerStatement(statement);
    }
    scopes_.pop_back();
    emit(CourseReturn{});
    sink_ = outer;
    const std::uint32_t last = static_cast<std::uint32_t>(course_.steps.size());
    if (last >= first) {
        lane.firstStep = first;
        lane.lastStep = last;
    }
    return lane;
}

// A branch block's statements; a bound lane keeps its final expression's
// value in a slot of its own, Unit when the block ends any other way
CourseSlotId CourseBuilder::lowerLaneValue(const std::vector<StmtId>& statements, bool isBound) {
    const std::size_t count = statements.size();
    const auto* last =
        count == 0 ? nullptr : std::get_if<ExprStmt>(&source_.stmt(statements.back()));
    const std::size_t body = last == nullptr ? count : count - 1;
    for (std::size_t i = 0; i < body; ++i) {
        lowerStatement(statements[i]);
    }
    if (!isBound) {
        if (last != nullptr) {
            emit(CourseEvaluate{lowerExpression(last->expr)});
        }
        return {};
    }
    if (last == nullptr) {
        const TyId unit = checked_.types.scalar(TyKind::Unit);
        const CourseSlotId slot = addSlot(unit, CourseSlotKind::Temporary);
        emit(CourseStore{slot, std::nullopt});
        return slot;
    }
    const ExprId value = lowerExpression(last->expr);
    const CourseSlotId slot = addSlot(typeOf(last->expr), CourseSlotKind::Temporary);
    emit(CourseStore{slot, value});
    return slot;
}

}  // namespace geas
