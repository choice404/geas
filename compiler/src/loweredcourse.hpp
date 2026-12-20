// The lowered course over the body layer's node set. The course lowering,
// course.hpp, builds the state machine the course hash is taken over, with
// its expressions in an arena of its own; the body lowering then turns
// every instruction into one of the operations below, each expression a
// node of the lowered arena, so a backend spells a course from the same
// nodes it spells a pledge body from. Slots and labels keep the numbers the
// state machine gave them
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "course.hpp"
#include "lowered.hpp"

namespace geas {

// A slot takes a value, already wrapped in the copy its type calls for
struct LCourseStore {
    std::int32_t slot;
    LExprId value;
};

struct LCourseAssign { LStmtId assign; };

// The assignment target walked before the effects its right side runs, so
// a bad index stops the course before a suspending operation. No place
// when the target is a bare slot
struct LCourseCheck { std::optional<LPlaceId> place; };

// An expression run for its effect, none for a bare slot read
struct LCourseEval { std::optional<LExprId> value; };

struct LCourseCall {
    std::uint32_t pledge;
    std::vector<LExprId> args;
    std::int32_t result;
};

struct LCourseArm {
    bool isTimeout;
    std::uint32_t signal;
    std::int64_t milliseconds;
    std::int32_t payload;
};

// A lane a fork starts, by its index in the course's lane table, with the
// range of step numbers inside it
struct LCourseLaneRef {
    std::uint32_t index;
    std::uint32_t firstStep;
    std::uint32_t lastStep;
};

// One suspending step: its number, checkpointed before the resume label,
// then the operation. A call names its pledge row and pledge, an await its
// signal row, a sleep its duration, a select its arms in source order, and
// together its calls, and a fork its lanes. A fault stops the step's lowering where it stands,
// after the calls of a together group that came before it
struct LCourseStep {
    std::uint32_t number;
    CourseStepKind kind;
    std::string name;
    std::uint32_t member = 0;
    std::optional<std::int64_t> withinMilliseconds;
    std::vector<LCourseCall> calls;
    std::optional<LExprId> duration;
    std::vector<LCourseArm> arms;
    std::vector<LCourseLaneRef> lanes;
    std::int32_t result = -1;
    std::optional<LFault> fault;
};

struct LCourseResume { LCourseStep step; };

struct LCourseLabel {
    std::int32_t label;
    bool isReferenced;
};

struct LCourseJump { std::int32_t target; };

struct LCourseBranch {
    LExprId condition;
    std::int32_t whenTrue;
    std::int32_t whenFalse;
};

struct LCourseReturn {};

// A dispatch arm: the pattern test, the stores of its bindings into their
// slots, and the label it jumps to; a fault when its bindings disagree with
// the slots the lowering gave them
struct LCourseMatchArm {
    LArmTest test;
    std::vector<LCourseStore> stores;
    std::int32_t target;
    std::optional<LFault> fault;
};

// The arms run in source order, the list ending at the first irrefutable
// one, and isCaught says the last arm catches every value; otherwise the
// dispatch falls to a stop no checked program reaches
struct LCourseMatch {
    LExprId scrutinee;
    std::vector<LCourseMatchArm> arms;
    bool isCaught;
};

struct LCourseSelectArm {
    std::optional<LExprId> payload;
    std::optional<LCourseMatchArm> arm;
    std::int32_t target;
};

struct LCourseSelect {
    std::int32_t choice;
    std::vector<LCourseSelectArm> arms;
    std::optional<LFault> fault;
};

// One pass of a for loop over a collection copy, a List one element at a
// time, a Map one key at a time, the element copied into variable when
// isCopied
struct LCourseForNext {
    bool isMap;
    std::int32_t collection;
    std::int32_t position;
    std::int32_t variable;
    bool isCopied;
    std::int32_t body;
    std::int32_t done;
};

using LCourseOp =
    std::variant<LCourseStore, LCourseAssign, LCourseCheck, LCourseEval, LCourseResume,
                 LCourseLabel, LCourseJump, LCourseBranch, LCourseReturn, LCourseMatch,
                 LCourseSelect, LCourseForNext, LFault>;

// A lane of a fork, its ops spelled as a function of their own
struct LCourseLane {
    std::uint32_t firstStep;
    std::uint32_t lastStep;
    std::vector<LCourseOp> ops;
};

}  // namespace geas
