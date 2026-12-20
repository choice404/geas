// The lowered course ops of the dump-ir listing, the ones the C course
// function spells in order. Slots print as s<N>, labels as L<N>, and a step
// prints its number, its kind, and what it waits on
#include "emittext.hpp"
#include "irdumper.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

std::string slotName(std::int32_t slot) {
    return joined("s", decimal(slot));
}

std::string labelName(std::int32_t label) {
    return joined("L", decimal(label));
}

std::string_view stepKindName(CourseStepKind kind) {
    switch (kind) {
        case CourseStepKind::Call: return "call";
        case CourseStepKind::Await: return "await";
        case CourseStepKind::Sleep: return "sleep";
        case CourseStepKind::Select: return "select";
        case CourseStepKind::Together: return "together";
        case CourseStepKind::Fork: return "fork";
    }
    return "call";
}

}  // namespace

void IRDumper::dumpCourseOps(int level, const std::vector<LCourseOp>& ops) {
    line(level, "lowered ops");
    for (const LCourseOp& op : ops) {
        dumpCourseOp(level + 1, op);
    }
}

// Each lane's ops under its index and step range, listed only for a course
// with a fork
void IRDumper::dumpCourseLanes(int level, const std::vector<LCourseLane>& lanes) {
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        line(level, joined("lane ", decimal(static_cast<std::int64_t>(i)), " steps ",
                           decimal(static_cast<std::int64_t>(lanes[i].firstStep)), "..",
                           decimal(static_cast<std::int64_t>(lanes[i].lastStep))));
        for (const LCourseOp& op : lanes[i].ops) {
            dumpCourseOp(level + 1, op);
        }
    }
}

void IRDumper::dumpCourseOp(int level, const LCourseOp& op) {
    std::visit(
        Overloaded{
            [&](const LCourseStore& n) { dumpCourseStore(level, n); },
            [&](const LCourseAssign& n) { dumpLoweredStmt(level, n.assign); },
            [&](const LCourseCheck& n) {
                line(level, "check place");
                if (n.place) dumpPlace(level + 1, *n.place);
            },
            [&](const LCourseEval& n) {
                line(level, "eval");
                if (n.value) dumpLowered(level + 1, *n.value);
            },
            [&](const LCourseResume& n) { dumpCourseStep(level, n.step); },
            [&](const LCourseLabel& n) {
                line(level, joined("label ", labelName(n.label), n.isReferenced ? "" : " unreferenced"));
            },
            [&](const LCourseJump& n) { line(level, joined("jump ", labelName(n.target))); },
            [&](const LCourseBranch& n) {
                line(level, joined("branch ", labelName(n.whenTrue), " else ", labelName(n.whenFalse)));
                dumpLowered(level + 1, n.condition);
            },
            [&](const LCourseReturn&) { line(level, "return"); },
            [&](const LCourseMatch& n) {
                line(level, n.isCaught ? "dispatch match" : "dispatch match or stop");
                dumpLowered(level + 1, n.scrutinee);
                for (const LCourseMatchArm& arm : n.arms) dumpCourseArm(level + 1, arm);
            },
            [&](const LCourseSelect& n) { dumpCourseSelect(level, n); },
            [&](const LCourseForNext& n) {
                line(level, joined("for next ", n.isMap ? "map " : "list ", slotName(n.collection),
                                   " at ", slotName(n.position), " into ", slotName(n.variable),
                                   n.isCopied ? " copied" : "", " body ", labelName(n.body),
                                   " done ", labelName(n.done)));
            },
            [&](const LFault& n) { dumpLoweredFault(level, n); },
        },
        op);
}

void IRDumper::dumpCourseStore(int level, const LCourseStore& store) {
    line(level, joined("store ", slotName(store.slot)));
    dumpLowered(level + 1, store.value);
}

// One suspending step and what it calls, awaits, or sleeps for
void IRDumper::dumpCourseStep(int level, const LCourseStep& step) {
    line(level, joined("step ", decimal(static_cast<std::int64_t>(step.number)), " ",
                       stepKindName(step.kind), step.name.empty() ? "" : " ", step.name,
                       step.result >= 0 ? joined(" into ", slotName(step.result)) : ""));
    for (const LCourseCall& call : step.calls) {
        line(level + 1, joined("call row ", decimal(static_cast<std::int64_t>(call.pledge)),
                               " into ", slotName(call.result)));
        dumpLoweredList(level + 2, call.args);
    }
    if (step.withinMilliseconds) {
        line(level + 1, joined("within ", decimal(*step.withinMilliseconds), "ms"));
    }
    if (step.duration) {
        dumpLowered(level + 1, *step.duration);
    }
    for (const LCourseLaneRef& lane : step.lanes) {
        line(level + 1, joined("lane ", decimal(static_cast<std::int64_t>(lane.index))));
    }
    for (const LCourseArm& arm : step.arms) {
        line(level + 1, arm.isTimeout
                            ? joined("arm timeout ", decimal(arm.milliseconds), "ms")
                            : joined("arm signal ", decimal(static_cast<std::int64_t>(arm.signal)),
                                     " payload ", slotName(arm.payload)));
    }
    if (step.fault) {
        dumpLoweredFault(level + 1, *step.fault);
    }
}

void IRDumper::dumpCourseArm(int level, const LCourseMatchArm& arm) {
    line(level, joined("arm to ", labelName(arm.target)));
    dumpArmTest(level + 1, arm.test);
    for (const LCourseStore& store : arm.stores) {
        dumpCourseStore(level + 1, store);
    }
    if (arm.fault) {
        dumpLoweredFault(level + 1, *arm.fault);
    }
}

void IRDumper::dumpCourseSelect(int level, const LCourseSelect& select) {
    line(level, joined("dispatch select on ", slotName(select.choice)));
    for (const LCourseSelectArm& arm : select.arms) {
        if (!arm.arm) {
            line(level + 1, joined("arm to ", labelName(arm.target)));
            continue;
        }
        line(level + 1, "payload");
        dumpLowered(level + 2, *arm.payload);
        dumpCourseArm(level + 1, *arm.arm);
    }
    if (select.fault) {
        dumpLoweredFault(level + 1, *select.fault);
    }
}

}  // namespace geas
