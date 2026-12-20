// Lowering a course's state machine onto the lowered body layer. Every
// instruction becomes one op, its expressions lowered in the course's own
// arena: a slot read is the slot, now() the clock, and every other form the
// node a pledge body would make. A slot takes the copy its own type calls
// for, the isolation a let makes. A dispatch lowers its arms in source
// order up to the first that catches every value
#include <unordered_map>

#include "emittext.hpp"
#include "lowerbody.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

// The labels some instruction jumps to; a label nothing names is marked so
// a backend can leave it out
void markLabels(const std::vector<CourseInstruction>& instructions,
                std::unordered_map<std::int32_t, bool>& labels) {
    const auto mark = [&](CourseLabelId label) { labels[label.index] = true; };
    for (const CourseInstruction& instruction : instructions) {
        std::visit(Overloaded{
            [&](const CourseJump& jump) { mark(jump.target); },
            [&](const CourseBranch& branch) {
                mark(branch.whenTrue);
                mark(branch.whenFalse);
            },
            [&](const CourseMatch& match) {
                for (const CourseMatchArm& arm : match.arms) { mark(arm.target); }
            },
            [&](const CourseSelect& select) {
                for (const CourseSelectArm& arm : select.arms) { mark(arm.target); }
            },
            [&](const CourseForNext& loop) {
                mark(loop.body);
                mark(loop.done);
            },
            [](const auto&) {},
        }, instruction);
    }
}

// Label numbers are unique across the course and its lanes, so one table
// serves every function
std::unordered_map<std::int32_t, bool> referencedLabels(const LoweredCourse& course) {
    std::unordered_map<std::int32_t, bool> labels;
    markLabels(course.instructions, labels);
    for (const CourseLane& lane : course.lanes) {
        markLabels(lane.instructions, labels);
    }
    return labels;
}

}  // namespace

void BodyLowering::lowerCourse(IRCourse& course) {
    beginBody(TyId{}, course.lo, course.hi);
    course_ = &course.lowered;
    const std::unordered_map<std::int32_t, bool> labels = referencedLabels(course.lowered);
    for (const CourseInstruction& instruction : course.lowered.instructions) {
        course.ops.push_back(lowerCourseInstruction(instruction, labels));
    }
    for (const CourseLane& lane : course.lowered.lanes) {
        LCourseLane lowered{lane.firstStep, lane.lastStep, {}};
        isInLane_ = true;
        for (const CourseInstruction& instruction : lane.instructions) {
            lowered.ops.push_back(lowerCourseInstruction(instruction, labels));
        }
        isInLane_ = false;
        course.lanes.push_back(std::move(lowered));
    }
    course_ = nullptr;
}

LCourseOp BodyLowering::lowerCourseInstruction(
    const CourseInstruction& instruction, const std::unordered_map<std::int32_t, bool>& labels) {
    return std::visit(Overloaded{
        [&](const CourseStore& store) { return lowerCourseStore(store); },
        [&](const CourseAssign& assign) {
            return LCourseOp{LCourseAssign{lowerAssign(AssignStmt{assign.target, assign.value})}};
        },
        [&](const CourseCheckTarget& check) { return lowerCourseCheck(check); },
        [&](const CourseEvaluate& evaluate) { return lowerCourseEval(evaluate); },
        [&](const CourseResume& resume) { return LCourseOp{LCourseResume{lowerCourseStep(resume)}}; },
        [&](const CourseLabel& label) {
            return LCourseOp{LCourseLabel{label.label.index, labels.contains(label.label.index)}};
        },
        [&](const CourseJump& jump) { return LCourseOp{LCourseJump{jump.target.index}}; },
        [&](const CourseBranch& branch) {
            const LExprId condition = lowerExpr(branch.condition, types().scalar(TyKind::Bool));
            return LCourseOp{
                LCourseBranch{condition, branch.whenTrue.index, branch.whenFalse.index}};
        },
        [&](const CourseReturn&) { return LCourseOp{LCourseReturn{}}; },
        [&](const CourseMatch& match) { return lowerCourseMatch(match); },
        [&](const CourseSelect& select) { return lowerCourseSelect(select); },
        [&](const CourseForNext& loop) { return lowerCourseForNext(loop); },
    }, instruction);
}

TyId BodyLowering::slotType(CourseSlotId slot) const {
    return course_->slots[static_cast<std::size_t>(slot.index)].type;
}

LFault BodyLowering::courseFault(std::string message) const {
    return LFault{spanLo_, spanHi_, std::move(message), {}};
}

// A slot store, the value copied when the slot's type is a composite
LCourseStore BodyLowering::courseStore(CourseSlotId slot, LExprId value) {
    return LCourseStore{slot.index, copyAs(value, slotType(slot))};
}

// A store with no value writes Unit
LCourseOp BodyLowering::lowerCourseStore(const CourseStore& store) {
    if (!store.value) {
        return LCourseStore{store.slot.index, make(types().scalar(TyKind::Unit), LUnit{})};
    }
    return courseStore(store.slot, lowerExpr(*store.value, slotType(store.slot)));
}

// The target of an assignment walked ahead of its right side. The final
// index of a map may insert, every other step of the path must already
// exist, and a list's final index is bounds checked
LCourseOp BodyLowering::lowerCourseCheck(const CourseCheckTarget& check) {
    if (course_->exprSlots[static_cast<std::size_t>(check.target.index)].index >= 0) {
        return LCourseCheck{std::nullopt};
    }
    const auto* index = std::get_if<IndexExpr>(&arena().expr(check.target).kind);
    const bool isFinalIndex = index != nullptr && check.canInsert;
    LPlaceId place = lowerPlace(isFinalIndex ? index->base : check.target);
    const bool isFaulted = std::holds_alternative<LPlaceFault>(out().place(place).kind);
    if (!isFaulted && isFinalIndex) {
        const TyNode node = nodeOf(placeType(place));
        if (node.kind == TyKind::List) {
            place = listPlace(place, node.args[0], index->index);
        }
    }
    return LCourseCheck{place};
}

LCourseOp BodyLowering::lowerCourseEval(const CourseEvaluate& evaluate) {
    if (course_->exprSlots[static_cast<std::size_t>(evaluate.value.index)].index >= 0) {
        return LCourseEval{std::nullopt};
    }
    return LCourseEval{lowerExpr(evaluate.value, TyId{})};
}

LCourseOp BodyLowering::lowerCourseForNext(const CourseForNext& loop) {
    const TyNode node = nodeOf(slotType(loop.collection));
    if (node.kind != TyKind::List && node.kind != TyKind::Map) {
        return unsupportedFault(spanLo_, spanHi_, "for over this type in a course");
    }
    return LCourseForNext{node.kind == TyKind::Map,       loop.collection.index,
                          loop.position.index,            loop.variable.index,
                          isComposite(slotType(loop.variable)), loop.body.index,
                          loop.done.index};
}

// One dispatch arm. An irrefutable arm names the scrutinee for its one
// binding and catches every value; a refutable arm's bindings must be the
// slots the lowering gave it, one for one
LCourseMatchArm BodyLowering::lowerCourseArm(PatternId pattern, TyId valueType,
                                             const std::vector<CoursePatternSlot>& bindings,
                                             CourseLabelId target, bool& isCaught) {
    LCourseMatchArm arm{{}, {}, target.index, std::nullopt};
    isCaught = isIrrefutable(pattern, valueType);
    if (isCaught) {
        arm.test.isIrrefutable = true;
        if (!bindings.empty()) {
            const LocalId alias = out().add(LLocal{"", valueType, LLocalKind::Alias});
            arm.test.alias = alias;
            arm.stores.push_back(courseStore(bindings.front().slot, readLocal(alias)));
        }
        return arm;
    }
    std::vector<HoistedBind> binds;
    collectBinds(pattern, valueType, binds);
    for (const HoistedBind& bind : binds) {
        arm.test.binds.push_back(bind.local);
    }
    if (binds.size() != bindings.size()) {
        arm.fault = courseFault("codegen: a course pattern binds other names than its slots");
        return arm;
    }
    patternTest(pattern, 0, valueType, binds, 0, arm.test);
    for (std::size_t i = 0; i < binds.size(); ++i) {
        arm.stores.push_back(courseStore(bindings[i].slot, readLocal(binds[i].local)));
    }
    return arm;
}

LCourseOp BodyLowering::lowerCourseMatch(const CourseMatch& match) {
    LCourseMatch lowered{lowerExpr(match.value, TyId{}), {}, false};
    const TyId type = typeOf(lowered.scrutinee);
    for (const CourseMatchArm& arm : match.arms) {
        bool isCaught = false;
        lowered.arms.push_back(
            lowerCourseArm(arm.pattern, type, arm.bindings, arm.target, isCaught));
        lowered.isCaught = isCaught;
        if (isCaught) {
            break;
        }
    }
    return lowered;
}

// The chosen arm's index sits in the step's result slot and an await arm's
// payload in its own slot, both written when the select answered ready
LCourseOp BodyLowering::lowerCourseSelect(const CourseSelect& select) {
    const CourseStep& step = course_->steps[static_cast<std::size_t>(select.step - 1)];
    LCourseSelect lowered{step.result.index, {}, std::nullopt};
    if (step.arms.size() != select.arms.size()) {
        lowered.fault = courseFault("codegen: a course select dispatch disagrees with its step");
        return lowered;
    }
    for (std::size_t i = 0; i < select.arms.size(); ++i) {
        const CourseSelectArm& arm = select.arms[i];
        LCourseSelectArm entry{std::nullopt, std::nullopt, arm.target.index};
        if (arm.pattern) {
            const CourseSlotId payload = step.arms[i].payload;
            const TyId type = slotType(payload);
            entry.payload = make(type, LSlotRead{payload.index});
            bool isCaught = false;
            entry.arm = lowerCourseArm(*arm.pattern, type, arm.bindings, arm.target, isCaught);
        }
        lowered.arms.push_back(std::move(entry));
    }
    return lowered;
}

}  // namespace geas
