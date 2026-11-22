// The two dispatches of a course. A match tests its arms in source order
// against the scrutinee, a select reads the arm index its step chose, and
// either one copies the arm's pattern bindings into their frame slots and
// jumps to the arm's label. The tests are the lowered match's own test
// programs in their do while zero blocks, so a course pattern means
// exactly what it means in a pledge body. A dispatch that no arm catches, a
// case a checked program cannot reach, stops the course rather than run an
// arm it did not choose
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string labelName(std::int32_t label) {
    return joined("label_", decimal(label));
}

}  // namespace

// Each binding's value, copied when its slot calls for it, into its slot
void CEmitter::genCourseStores(const std::vector<LCourseStore>& stores) {
    for (const LCourseStore& store : stores) {
        const CValue value = genExpr(store.value);
        line(joined(slotText(store.slot), " = ", value.name, ";"));
    }
}

/**
 * Emits one arm of a course dispatch: the test against value, the bindings
 * stored into their slots, and the jump to the arm's label.
 * @params arm - the lowered arm, value - the value it tests
 */
void CEmitter::genCourseArm(const LCourseMatchArm& arm, const CValue& value) {
    if (arm.test.isIrrefutable) {
        if (arm.test.alias) {
            bindLocal(*arm.test.alias, value.name);
        }
        genCourseStores(arm.stores);
        line(joined("goto ", labelName(arm.target), ";"));
        return;
    }
    nameBinds(arm.test);
    if (arm.fault) {
        genFault(*arm.fault);
        return;
    }
    openCourseBlock();
    for (const LocalId bind : arm.test.binds) {
        line(joined("GeasValue ", localName(bind), " = {0};"));
    }
    const std::string hit = freshName();
    genArmTest(arm.test, value.name, hit);
    line(joined("if (", hit, ") {"));
    ++indent_;
    genCourseStores(arm.stores);
    line(joined("goto ", labelName(arm.target), ";"));
    --indent_;
    line("}");
    closeCourseBlock();
}

void CEmitter::genCourseNoArm() {
    line("f->status = GEAS_ERR_STATE;");
    line("return GEAS_COURSE_STOPPED;");
}

void CEmitter::genCourseMatch(const LCourseMatch& match) {
    openCourseBlock();
    const CValue scrutinee = genExpr(match.scrutinee);
    for (const LCourseMatchArm& arm : match.arms) {
        genCourseArm(arm, scrutinee);
    }
    if (!match.isCaught) {
        genCourseNoArm();
    }
    closeCourseBlock();
}

// The chosen index sits in the step's result slot and an await arm's payload
// in its own slot, both written when the select answered ready
void CEmitter::genCourseSelectDispatch(const LCourseSelect& select) {
    if (select.fault) {
        genFault(*select.fault);
        return;
    }
    openCourseBlock();
    const std::string choice = slotText(select.choice);
    for (std::size_t i = 0; i < select.arms.size(); ++i) {
        const LCourseSelectArm& arm = select.arms[i];
        line(joined("if (", choice, ".as.i == ", decimal(static_cast<std::int64_t>(i)), ") {"));
        ++indent_;
        if (arm.arm) {
            genCourseArm(*arm.arm, genExpr(*arm.payload));
        } else {
            line(joined("goto ", labelName(arm.target), ";"));
        }
        --indent_;
        line("}");
    }
    genCourseNoArm();
    closeCourseBlock();
}

}  // namespace geas
