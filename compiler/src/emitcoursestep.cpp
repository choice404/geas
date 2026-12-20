// The suspending operations of a course. Each one is a numbered step: the
// step number is stored in the frame and checkpointed first, then the resume
// label the dispatch switch jumps to, then the operation itself, polled.
// Its argument and arm arrays are rebuilt from slots after the label, since
// a re-entry jumps straight to it. A status that is not GEAS_OK records the
// status and stops the course without touching a slot, a poll that is not
// ready suspends it, and a ready operation lands its value in the step's
// result slot. A step the lowering faulted raises its fault where it stood
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string countOf(std::size_t count) {
    return decimal(static_cast<std::int64_t>(count));
}

std::string stepLabel(std::uint32_t step) {
    return joined("step_", decimal(static_cast<std::int64_t>(step)));
}

}  // namespace

void CEmitter::genCourseResume(const LCourseStep& step) {
    line(joined("f->step = ", decimal(step.number), ";"));
    openCourseBlock();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_checkpoint(ctx, f);"));
    returnUnlessOk(status);
    closeCourseBlock();
    courseLabel(stepLabel(step.number));
    openCourseBlock();
    switch (step.kind) {
        case CourseStepKind::Call: genCourseCall(step); break;
        case CourseStepKind::Await: genCourseAwait(step); break;
        case CourseStepKind::Sleep: genCourseSleep(step); break;
        case CourseStepKind::Select: genCourseSelect(step); break;
        case CourseStepKind::Together: genCourseTogether(step); break;
        case CourseStepKind::Fork: genCourseFork(step); break;
    }
    closeCourseBlock();
}

// The argument array of one pledge call, NULL for a pledge that takes none
std::string CEmitter::genCourseArgs(const std::vector<LExprId>& args) {
    return genValueArray(genArgs(args));
}

// The ready flag a polled operation answers through, waiting until told
std::string CEmitter::genReadyFlag() {
    std::string ready = freshName();
    line(joined("uint32_t ", ready, " = GEAS_COURSE_WAIT;"));
    return ready;
}

void CEmitter::suspendUnlessReady(std::string_view ready) {
    line(joined("if (", ready, " != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;"));
}

void CEmitter::genCourseCall(const LCourseStep& step) {
    if (step.fault) {
        genFault(*step.fault);
        return;
    }
    const LCourseCall& call = step.calls.front();
    line(joined("/* call ", step.name, " */"));
    const std::string array = genCourseArgs(call.args);
    const std::string result = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_call(ctx, f, ", decimal(call.pledge), ", ",
                array, ", ", countOf(call.args.size()), ", &", result, ");"));
    returnUnlessOk(status);
    line(joined(slotText(call.result), " = ", result, ";"));
}

// await without within yields the raw payload, with within an Option of it
void CEmitter::genCourseAwait(const LCourseStep& step) {
    if (step.fault) {
        genFault(*step.fault);
        return;
    }
    line(joined("/* await ", step.name, " */"));
    const std::string ready = genReadyFlag();
    const std::string result = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_await(ctx, f, ", decimal(step.member), ", ",
                step.withinMilliseconds ? "1" : "0", ", ",
                decimal(step.withinMilliseconds.value_or(0)), ", &", ready, ", &", result, ");"));
    returnUnlessOk(status);
    suspendUnlessReady(ready);
    line(joined(slotText(step.result), " = ", result, ";"));
}

void CEmitter::genCourseSleep(const LCourseStep& step) {
    if (step.fault) {
        genFault(*step.fault);
        return;
    }
    const CValue duration = genExpr(*step.duration);
    const std::string ready = genReadyFlag();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_sleep(ctx, f, ", duration.name, ".as.i, &",
                ready, ");"));
    returnUnlessOk(status);
    suspendUnlessReady(ready);
}

// The arm table of a select in source order, since the runtime takes the
// first ready arm in arm order
std::string CEmitter::genCourseArmTable(const LCourseStep& step) {
    std::string arms;
    for (const LCourseArm& arm : step.arms) {
        arms.append(arms.empty() ? "" : ", ");
        arms.append(arm.isTimeout ? joined("{ 1, 0, ", decimal(arm.milliseconds), " }")
                                  : joined("{ 0, ", decimal(arm.signal), ", 0 }"));
    }
    std::string table = freshName();
    line(joined("const GeasCourseArm ", table, "[", countOf(step.arms.size()), "] = { ", arms,
                " };"));
    return table;
}

// The step's result slot holds the chosen arm's index, and an await arm's
// payload lands in that arm's payload slot before dispatch
void CEmitter::genCourseSelect(const LCourseStep& step) {
    if (step.fault) {
        genFault(*step.fault);
        return;
    }
    const std::string table = genCourseArmTable(step);
    const std::string ready = genReadyFlag();
    const std::string chosen = freshName();
    line(joined("uint32_t ", chosen, " = 0;"));
    const std::string payload = newValue();
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_select(ctx, f, ", table, ", ",
                countOf(step.arms.size()), ", &", ready, ", &", chosen, ", &", payload, ");"));
    returnUnlessOk(status);
    suspendUnlessReady(ready);
    const std::string choice = newValue();
    setTag(choice, "GEAS_TY_INT");
    line(joined(choice, ".as.i = (int64_t)", chosen, ";"));
    line(joined(slotText(step.result), " = ", choice, ";"));
    for (std::size_t i = 0; i < step.arms.size(); ++i) {
        if (!step.arms[i].isTimeout) {
            line(joined("if (", chosen, " == ", countOf(i), ") ", slotText(step.arms[i].payload),
                        " = ", payload, ";"));
        }
    }
}

// The call table of a together group: every argument array is rebuilt
// first, each call naming its own. Empty after a fault, which lands once
// the calls before it have built theirs
std::string CEmitter::genCourseCallTable(const LCourseStep& step) {
    std::string calls;
    for (const LCourseCall& call : step.calls) {
        const std::string array = genCourseArgs(call.args);
        calls.append(calls.empty() ? "" : ", ");
        calls.append(joined("{ ", decimal(call.pledge), ", ", array, ", ",
                            countOf(call.args.size()), " }"));
    }
    if (step.fault) {
        genFault(*step.fault);
        return "";
    }
    std::string table = freshName();
    line(joined("const GeasCourseCall ", table, "[", countOf(step.calls.size()), "] = { ", calls,
                " };"));
    return table;
}

// The calls start together; the outcomes land in the calls' result slots in
// call order, and the question marks the lowering placed after the step
// apply in statement order
void CEmitter::genCourseTogether(const LCourseStep& step) {
    // A group with no call has nothing to wait for
    if (step.calls.empty() && !step.fault) {
        return;
    }
    const std::string table = genCourseCallTable(step);
    if (table.empty()) {
        return;
    }
    const std::string ready = genReadyFlag();
    const std::string outs = freshName();
    line(joined("GeasValue ", outs, "[", countOf(step.calls.size()), "] = {{0}};"));
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_together(ctx, f, ", table, ", ",
                countOf(step.calls.size()), ", &", ready, ", ", outs, ");"));
    returnUnlessOk(status);
    suspendUnlessReady(ready);
    for (std::size_t i = 0; i < step.calls.size(); ++i) {
        line(joined(slotText(step.calls[i].result), " = ", outs, "[", countOf(i), "];"));
    }
}

}  // namespace geas
