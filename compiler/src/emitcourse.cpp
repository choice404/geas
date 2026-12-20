// The course function. A lowered course becomes one resumable C function,
// static uint32_t k_<Contract>_course(void* ctx, GeasCourseFrame* f), a
// state machine the runtime enters again at its saved step. The function
// opens with a dispatch switch that jumps to the resume label of the saved
// step, then spells the course's lowered ops in order.
//
// Every course local, every hidden value, and a for loop's collection copy
// and position live in f->slots, read and written through the slot a
// lowered slot read or slot place names. C locals hold only values that die
// inside one instruction: each instruction lowers inside its own brace
// block, so the labels the dispatch switch and the jumps reach all sit at
// function scope with no C local in scope, and no goto ever crosses an
// initialization. No array in the function has a runtime length
#include <algorithm>

#include "emitc.hpp"
#include "emittext.hpp"
#include "hash.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

std::string labelName(std::int32_t label) {
    return joined("label_", decimal(label));
}

std::string stepLabel(std::uint32_t step) {
    return joined("step_", decimal(static_cast<std::int64_t>(step)));
}

}  // namespace

/**
 * Emits the course function of one contract.
 * @params contract - the contract whose lowered course is emitted
 * @returns {std::string} - the function's name, empty when the contract has no course
 */
std::string CEmitter::emitCourse(const IRContract& contract) {
    if (!contract.course) {
        return "";
    }
    const LoweredCourse& course = contract.course->lowered;
    const std::string function = joined(contractStem(contract.name), "_course");
    laneFunctions_ = emitCourseLanes(*contract.course, function);
    beginBody();
    course_ = &course;
    for (const LCourseOp& op : contract.course->ops) {
        genCourseOp(op);
    }
    course_ = nullptr;
    top(joined("static uint32_t ", function, "(void* ctx, GeasCourseFrame* f) {"));
    top("    GeasContract* cc = (GeasContract*)ctx;");
    top("    (void)cc;");
    emitCourseDispatch(contract.course->ops);
    out_.append(body_);
    body_.clear();
    top("}");
    top("");
    laneFunctions_.clear();
    return function;
}

// The switch on the saved step: 0 starts at the top, every resume point the
// ops hold jumps to its label in step order, and a step the function never
// numbered stops the course. A lane's steps sit in the lane's own function
void CEmitter::emitCourseDispatch(const std::vector<LCourseOp>& ops) {
    std::vector<std::uint32_t> steps;
    for (const LCourseOp& op : ops) {
        if (const auto* resume = std::get_if<LCourseResume>(&op)) {
            steps.push_back(resume->step.number);
        }
    }
    std::ranges::sort(steps);
    top("    switch (f->step) {");
    top("        case 0: break;");
    for (const std::uint32_t step : steps) {
        top(joined("        case ", decimal(step), ": goto ", stepLabel(step), ";"));
    }
    top("        default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;");
    top("    }");
}

/**
 * The descriptor line that carries the course: its function, slot count, and
 * fingerprint, written with designators so every tail field before it reads
 * as zero when the contract declares no other workflow surface.
 * @params contract - the contract, function - the course function's name
 * @returns {std::string} - the line, empty when the contract has no course
 */
std::string CEmitter::emitCourseTail(const IRContract& contract, std::string_view function) {
    if (function.empty() || !contract.course) {
        return "";
    }
    const LoweredCourse& course = contract.course->lowered;
    return joined("    .course_fn = ", function, ", .course_nslots = ",
                  decimal(static_cast<std::int64_t>(course.slots.size())), ", .course_hash = 0x",
                  hashHex16(course.courseHash), "ULL,");
}

void CEmitter::genCourseOp(const LCourseOp& op) {
    std::visit(Overloaded{
        [&](const LCourseStore& store) { genCourseStore(store); },
        [&](const LCourseAssign& assign) {
            openCourseBlock();
            genStmt(assign.assign);
            closeCourseBlock();
        },
        [&](const LCourseCheck& check) { genCourseCheck(check); },
        [&](const LCourseEval& evaluate) { genCourseEval(evaluate); },
        [&](const LCourseResume& resume) { genCourseResume(resume.step); },
        [&](const LCourseLabel& label) {
            if (label.isReferenced) {
                courseLabel(labelName(label.label));
            }
        },
        [&](const LCourseJump& jump) { line(joined("goto ", labelName(jump.target), ";")); },
        [&](const LCourseBranch& branch) { genCourseBranch(branch); },
        [&](const LCourseReturn&) { line("return GEAS_COURSE_DONE;"); },
        [&](const LCourseMatch& match) { genCourseMatch(match); },
        [&](const LCourseSelect& select) { genCourseSelectDispatch(select); },
        [&](const LCourseForNext& loop) { genCourseForNext(loop); },
        [&](const LFault& fault) { genFault(fault); },
    }, op);
}

// A label sits at function scope, flush left, reached only by goto
void CEmitter::courseLabel(std::string_view name) {
    body_.append(name);
    body_.append(":\n");
}

// Opens the brace block one instruction lowers inside
void CEmitter::openCourseBlock() {
    courseBlockMarks_.push_back(body_.size());
    line("{");
    ++indent_;
    courseBlockMarks_.push_back(body_.size());
}

// Closes the block, dropping its braces when nothing landed inside
void CEmitter::closeCourseBlock() {
    --indent_;
    const std::size_t opened = courseBlockMarks_.back();
    courseBlockMarks_.pop_back();
    const std::size_t start = courseBlockMarks_.back();
    courseBlockMarks_.pop_back();
    if (body_.size() == opened) {
        body_.resize(start);
        return;
    }
    line("}");
}

std::string CEmitter::slotText(std::int32_t slot) const {
    return joined("f->slots[", decimal(slot), "]");
}

// A slot takes the store's value, already copied when its type is a composite
void CEmitter::genCourseStore(const LCourseStore& store) {
    openCourseBlock();
    const CValue value = genExpr(store.value);
    line(joined(slotText(store.slot), " = ", value.name, ";"));
    closeCourseBlock();
}

// An expression run for its effect; a bare slot read has none
void CEmitter::genCourseEval(const LCourseEval& evaluate) {
    if (!evaluate.value) {
        return;
    }
    openCourseBlock();
    const CValue value = genExpr(*evaluate.value);
    line(joined("(void)", value.name, ";"));
    closeCourseBlock();
}

// Walks an assignment target before the effects its right side runs, so a
// bad index stops the course before a suspending operation
void CEmitter::genCourseCheck(const LCourseCheck& check) {
    if (!check.place) {
        return;
    }
    openCourseBlock();
    const std::optional<std::string> pointer = genPlace(*check.place);
    if (pointer) {
        line(joined("(void)", *pointer, ";"));
    }
    closeCourseBlock();
}

void CEmitter::genCourseBranch(const LCourseBranch& branch) {
    openCourseBlock();
    const CValue condition = genExpr(branch.condition);
    line(joined("if (", condition.name, ".as.b) goto ", labelName(branch.whenTrue), ";"));
    line(joined("goto ", labelName(branch.whenFalse), ";"));
    closeCourseBlock();
}

// One pass of a for loop over the collection copy: a List steps one element
// at a time, a Map its flat [k0, v0, k1, v1, ...] store one key at a time
void CEmitter::genCourseForNext(const LCourseForNext& loop) {
    const std::string collection = slotText(loop.collection);
    const std::string position = slotText(loop.position);
    const std::string_view stride = loop.isMap ? "2" : "1";
    openCourseBlock();
    const std::string index = freshName();
    line(joined("uint64_t ", index, " = (uint64_t)", position, ".as.i * ", stride, ";"));
    line(joined("if (", index, " >= ", collection, ".as.list.len) goto ", labelName(loop.done),
                ";"));
    const std::string element = freshName();
    line(joined("GeasValue ", element, " = ((const GeasValue*)", collection, ".as.list.data)[",
                index, "];"));
    line(joined(position, ".as.i += 1;"));
    const std::string value = loop.isCopied ? genDeepCopy(element) : element;
    line(joined(slotText(loop.variable), " = ", value, ";"));
    line(joined("goto ", labelName(loop.body), ";"));
    closeCourseBlock();
}

}  // namespace geas
