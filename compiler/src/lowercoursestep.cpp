// Lowering the suspending steps of a course. Each step keeps its number
// and names its operation's rows: the pledge a call makes and its
// arguments lowered against that pledge's parameters, the signal an await
// takes, the duration a sleep waits, the arms of a select in source order,
// and the calls of a together group. A row outside the descriptor's
// pledges table, a case a checked program cannot reach, is a fault where
// the step stood
#include "emittext.hpp"
#include "lowerbody.hpp"

namespace geas {

LCourseStep BodyLowering::lowerCourseStep(const CourseResume& resume) {
    const CourseStep& step = course_->steps[static_cast<std::size_t>(resume.step - 1)];
    LCourseStep lowered{};
    lowered.number = step.number;
    lowered.kind = step.kind;
    lowered.result = step.result.index;
    lowered.withinMilliseconds = step.withinMilliseconds;
    switch (step.kind) {
        case CourseStepKind::Call: lowerCourseCall(step, lowered); break;
        case CourseStepKind::Await: lowerCourseAwait(step, lowered); break;
        case CourseStepKind::Sleep: lowerCourseSleep(step, lowered); break;
        case CourseStepKind::Select: lowerCourseArms(step, lowered); break;
        case CourseStepKind::Together: lowerCourseTogether(step, lowered); break;
        case CourseStepKind::Fork: lowerCourseFork(step, lowered); break;
    }
    return lowered;
}

// Whether a row names a pledge before every signal, or a signal after them
// all, the fault landing in fault when it does not
bool BodyLowering::checkMember(std::uint32_t member, bool isSignal, std::string_view what,
                               std::optional<LFault>& fault) const {
    const std::size_t pledges = contract_->pledges.size();
    const std::size_t rows = pledges + contract_->signals.size();
    const bool isInRange = isSignal ? member >= pledges && member < rows : member < pledges;
    if (!isInRange) {
        fault = courseFault(joined("codegen: a course ", what, " names no ",
                                   isSignal ? "signal" : "pledge", " of the pledges table"));
    }
    return isInRange;
}

std::vector<LExprId> BodyLowering::lowerCourseArgs(std::uint32_t pledge,
                                                   const std::vector<ExprId>& args) {
    const CallableSig& sig = contract_->pledges[pledge].sig;
    std::vector<LExprId> values;
    for (std::size_t i = 0; i < args.size(); ++i) {
        values.push_back(lowerExpr(args[i], i < sig.params.size() ? sig.params[i] : TyId{}));
    }
    return values;
}

void BodyLowering::lowerCourseCall(const CourseStep& step, LCourseStep& lowered) {
    const std::uint32_t pledge = step.member.value_or(0);
    lowered.member = pledge;
    if (!checkMember(pledge, false, "call", lowered.fault)) {
        return;
    }
    lowered.name = contract_->pledges[pledge].name;
    lowered.calls.push_back(
        LCourseCall{pledge, lowerCourseArgs(pledge, step.arguments), step.result.index});
}

// await without within answers the raw payload, with within an Option of it
void BodyLowering::lowerCourseAwait(const CourseStep& step, LCourseStep& lowered) {
    const std::uint32_t signal = step.member.value_or(0);
    lowered.member = signal;
    if (!checkMember(signal, true, "await", lowered.fault)) {
        return;
    }
    lowered.name = contract_->signals[signal - contract_->pledges.size()].name;
}

void BodyLowering::lowerCourseSleep(const CourseStep& step, LCourseStep& lowered) {
    if (step.arguments.empty()) {
        lowered.fault = courseFault("codegen: a course sleep carries no duration");
        return;
    }
    lowered.duration = lowerExpr(step.arguments.front(), types().scalar(TyKind::Duration));
}

// The arms of a select in source order, since the runtime takes the first
// ready arm in arm order
void BodyLowering::lowerCourseArms(const CourseStep& step, LCourseStep& lowered) {
    if (step.arms.empty()) {
        lowered.fault = courseFault("codegen: a course select carries no arm");
        return;
    }
    for (const CourseWaitArm& arm : step.arms) {
        if (!arm.isTimeout && !checkMember(arm.signal, true, "select arm", lowered.fault)) {
            return;
        }
        lowered.arms.push_back(
            LCourseArm{arm.isTimeout, arm.signal, arm.milliseconds, arm.payload.index});
    }
}

// The calls of a together group, each with its own arguments; the question
// marks the lowering placed after the step apply in statement order
void BodyLowering::lowerCourseTogether(const CourseStep& step, LCourseStep& lowered) {
    for (const CourseCall& call : step.calls) {
        if (!checkMember(call.pledge, false, "together call", lowered.fault)) {
            return;
        }
        lowered.calls.push_back(
            LCourseCall{call.pledge, lowerCourseArgs(call.pledge, call.arguments),
                        call.result.index});
    }
}

// The lanes of a fork in statement order, each with its step range
void BodyLowering::lowerCourseFork(const CourseStep& step, LCourseStep& lowered) {
    for (const std::uint32_t index : step.lanes) {
        if (index >= course_->lanes.size()) {
            lowered.fault = courseFault("codegen: a course fork names no lane of the lane table");
            return;
        }
        const CourseLane& lane = course_->lanes[index];
        lowered.lanes.push_back(LCourseLaneRef{index, lane.firstStep, lane.lastStep});
    }
}

}  // namespace geas
