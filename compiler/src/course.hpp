// The resumable course representation consumed by the emitter
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "bodyarena.hpp"
#include "expruse.hpp"
#include "types.hpp"

namespace geas {

struct CheckedProgram;

using CourseSlotId = NodeId<struct CourseSlotTag>;
using CourseLabelId = NodeId<struct CourseLabelTag>;

enum class CourseSlotKind { Local, Temporary, Collection, Position, Choice, Payload };
enum class CourseStepKind { Call, Await, Sleep, Select, Together, Fork };

struct CourseSlot {
    CourseSlotId id;
    std::string name;
    TyId type;
    CourseSlotKind kind;
    bool isMutable = false;
};

// A together call has no separate resume point; the group owns the poll
struct CourseCall {
    std::uint32_t pledge = 0;
    std::vector<ExprId> arguments;
    CourseSlotId result;
    bool hasQuestion = false;
    // The source span of the call, read by geas doc and never hashed
    std::int64_t lo = -1;
    std::int64_t hi = -1;
};

// Signal indices include the descriptor's pledge count as their offset
struct CourseWaitArm {
    bool isTimeout = false;
    std::uint32_t signal = 0;
    std::int64_t milliseconds = 0;
    CourseSlotId payload;
};

struct CourseStep {
    std::uint32_t number = 0;
    CourseStepKind kind = CourseStepKind::Call;
    std::optional<std::uint32_t> member;
    std::vector<ExprId> arguments;
    CourseSlotId result;
    bool hasQuestion = false;
    std::optional<std::int64_t> withinMilliseconds;
    std::vector<CourseWaitArm> arms;
    std::vector<CourseCall> calls;
    // A fork's lanes, by their index in the course's lane table
    std::vector<std::uint32_t> lanes;
    // The source span of the operation, read by geas doc and never hashed
    std::int64_t lo = -1;
    std::int64_t hi = -1;
};

// A missing value writes Unit, otherwise Store copies the expression value
struct CourseStore {
    CourseSlotId slot;
    std::optional<ExprId> value;
};
struct CourseAssign { ExprId target; ExprId value; };
// Validate an evaluated lvalue path before later effects run; the final map
// index may insert a key, while every intermediate index must already exist
struct CourseCheckTarget { ExprId target; bool canInsert; };
struct CourseEvaluate { ExprId value; };
struct CourseResume { std::uint32_t step; };
struct CourseLabel { CourseLabelId label; };
struct CourseJump { CourseLabelId target; };
struct CourseBranch {
    ExprId condition;
    CourseLabelId whenTrue;
    CourseLabelId whenFalse;
};
struct CourseReturn {};

// A binding pattern copies its matched value into this frame slot
struct CoursePatternSlot { PatternId pattern; CourseSlotId slot; };
struct CourseMatchArm {
    PatternId pattern;
    CourseLabelId target;
    std::vector<CoursePatternSlot> bindings;
};
struct CourseMatch {
    ExprId value;
    std::vector<CourseMatchArm> arms;
};
struct CourseSelectArm {
    std::optional<PatternId> pattern;
    CourseLabelId target;
    std::vector<CoursePatternSlot> bindings;
};
struct CourseSelect {
    std::uint32_t step;
    std::vector<CourseSelectArm> arms;
};

// Tests the copied collection, copies its next element or key into variable,
// advances position, and jumps to body or done; continue jumps to this test
struct CourseForNext {
    CourseSlotId collection;
    CourseSlotId position;
    CourseSlotId variable;
    CourseLabelId body;
    CourseLabelId done;
};

using CourseInstruction = std::variant<CourseStore, CourseAssign, CourseCheckTarget, CourseEvaluate, CourseResume,
    CourseLabel, CourseJump, CourseBranch, CourseReturn, CourseMatch, CourseSelect, CourseForNext>;

// A lane of a fork, a together with a branch in it. Its instructions end
// in a return and run as a function of their own, its steps numbered from
// firstStep through lastStep, both 0 for a lane with no step. value is the
// slot a bound lane leaves its value in
struct CourseLane {
    std::uint32_t firstStep = 0;
    std::uint32_t lastStep = 0;
    std::vector<CourseInstruction> instructions;
    CourseSlotId value;
};

struct LoweredCourse {
    // Expression and pattern ids address this arena, never the original AST
    // Literal patterns point to copied literals in the same expression arena
    BodyArena ast;
    std::vector<TyId> exprTypes;
    std::vector<ExprUse> exprUses;
    std::vector<CourseSlotId> exprSlots;
    std::vector<CourseSlot> slots;
    std::vector<CourseStep> steps;
    std::vector<CourseInstruction> instructions;
    std::vector<CourseLane> lanes;
    std::uint64_t courseHash = 0;
};

/**
 * Lowers every checked course into the table keyed by its contract declaration
 * @params checked - the checked program and the table receiving its courses
 * @returns {std::expected<void, std::string>} - success or an unparkable hidden value diagnostic
 */
std::expected<void, std::string> lowerCourses(CheckedProgram& checked);

// courseHash is FNV-1a 64 of the canonical text of the lowered course, see
// CourseDumpMode in coursedumper.hpp, then the layout segments of every
// declared record and sum a slot type reaches, then the schema segments of
// the contract, see shape.hpp. Comments and spacing never reach it
// Steps are numbered in lexical preorder, before their operands and arms; a
// fork's number comes before the steps of its lanes, which follow in lane
// order
// Execution follows instructions and can visit those numbers in another order
// A step result holds the raw operation value; Select holds the chosen arm
// index and copies the payload to that arm's typed slot before dispatch
// hasQuestion records syntax; Question expressions in instructions perform
// the unwrap, after the whole group completes for a Together step

}  // namespace geas
