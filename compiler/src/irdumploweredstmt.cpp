// The lowered statements, places, match arms, amends items, and course ops
// of the dump-ir listing. A test program prints one op a line, its pattern
// values numbered from v0, the scrutinee, each unbox or field read opening
// the next
#include <array>

#include "emittext.hpp"
#include "irdumper.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

std::string valueText(std::int32_t value) {
    return joined("v", decimal(value));
}

}  // namespace

// One lowered body: its parameters and its block
void IRDumper::dumpLoweredBody(int level, const LBody& body) {
    line(level, body.isEpisode ? "lowered episode" : "lowered");
    for (const LocalId param : body.params) {
        line(level + 1, joined("param ", localText(param)));
    }
    dumpLoweredBlock(level + 1, body.block);
}

void IRDumper::dumpLoweredBlock(int level, LBlockId block) {
    for (const LStmtId stmt : ir_.lowered.block(block).stmts) {
        dumpLoweredStmt(level, stmt);
    }
}

void IRDumper::dumpLoweredStmt(int level, LStmtId id) {
    std::visit(
        Overloaded{
            [&](const LLet& s) {
                line(level, joined("let ", localText(s.local)));
                dumpLowered(level + 1, s.value);
            },
            [&](const LAssign& s) {
                line(level, "assign");
                dumpPlace(level + 1, s.place);
                if (s.value) dumpLowered(level + 1, *s.value);
            },
            [&](const LMapSet& s) {
                line(level, "map set");
                dumpPlace(level + 1, s.place);
                dumpLowered(level + 1, s.key);
                dumpLowered(level + 1, s.value);
            },
            [&](const LReturn& s) {
                line(level, s.value ? "return" : "return unit");
                if (s.value) dumpLowered(level + 1, *s.value);
            },
            [&](const LIf& s) {
                line(level, "if");
                dumpLowered(level + 1, s.condition);
                line(level + 1, "then");
                dumpLoweredBlock(level + 2, s.thenBlock);
                if (s.elseBlock) {
                    line(level + 1, "else");
                    dumpLoweredBlock(level + 2, *s.elseBlock);
                }
            },
            [&](const LWhile& s) {
                line(level, "while");
                dumpLowered(level + 1, s.condition);
                line(level + 1, "do");
                dumpLoweredBlock(level + 2, s.body);
            },
            [&](const LFor& s) {
                line(level, joined(s.isMap ? "for map " : "for list ", localText(s.variable)));
                dumpLowered(level + 1, s.iterable);
                line(level + 1, "do");
                dumpLoweredBlock(level + 2, s.body);
            },
            [&](const LBreak&) { line(level, "break"); },
            [&](const LContinue&) { line(level, "continue"); },
            [&](const LEval& s) {
                line(level, "eval");
                dumpLowered(level + 1, s.value);
            },
            [&](const LFault& s) { dumpLoweredFault(level, s); },
        },
        ir_.lowered.stmt(id));
}

void IRDumper::dumpLoweredFault(int level, const LFault& fault) {
    line(level, joined("fault ", fault.message));
    dumpLoweredList(level + 1, fault.operands);
}

// A place prints root last, the way it is read: outermost step first
void IRDumper::dumpPlace(int level, LPlaceId id) {
    const LPlace& place = ir_.lowered.place(id);
    const std::string type = joined(" : ", typeText(place.type));
    std::visit(
        Overloaded{
            [&](const LPlaceLocal& n) { line(level, joined("place local ", localText(n.local), type)); },
            [&](const LPlaceSlot& n) { line(level, joined("place slot ", decimal(n.slot), type)); },
            [&](const LPlaceField& n) {
                line(level, joined("place field ", decimal(n.index), type));
                dumpPlace(level + 1, n.base);
            },
            [&](const LPlaceList& n) {
                line(level, joined("place list checked", type));
                dumpPlace(level + 1, n.base);
                dumpLowered(level + 1, n.position);
            },
            [&](const LPlaceMap& n) {
                line(level, joined("place map present", type));
                dumpPlace(level + 1, n.base);
                dumpLowered(level + 1, n.key);
            },
            [&](const LPlaceFault& n) {
                line(level, joined("place fault ", n.fault.message));
                if (n.base) dumpPlace(level + 1, *n.base);
                dumpLoweredList(level + 1, n.fault.operands);
            },
        },
        place.kind);
}

void IRDumper::dumpLoweredMatch(int level, const LMatch& match) {
    dumpLowered(level, match.scrutinee);
    for (const LArm& arm : match.arms) {
        line(level, "arm");
        dumpArmTest(level + 1, arm.test);
        line(level + 1, "body");
        dumpLoweredBlock(level + 2, arm.block);
        if (arm.value) {
            line(level + 1, "value");
            dumpLowered(level + 2, *arm.value);
        }
    }
}

// The bindings an arm hoists, then its test program
void IRDumper::dumpArmTest(int level, const LArmTest& test) {
    if (test.isIrrefutable) {
        line(level, test.alias ? joined("always as ", localText(*test.alias)) : "always");
        return;
    }
    for (const LocalId bind : test.binds) {
        line(level, joined("hoist ", localText(bind)));
    }
    std::int32_t opened = 0;
    for (const LPatternOp& op : test.ops) {
        dumpPatternOp(level, op, opened);
    }
}

void IRDumper::dumpPatternOp(int level, const LPatternOp& op, std::int32_t& opened) {
    std::visit(
        Overloaded{
            [&](const LTagTest& n) {
                line(level, joined("test tag ", valueText(n.value), " is ", decimal(n.tag)));
            },
            [&](const LUnboxRead& n) {
                line(level, joined(valueText(++opened), " = unbox ", valueText(n.value)));
            },
            [&](const LFieldRead& n) {
                line(level, joined(valueText(++opened), " = field ", decimal(n.index), " of ",
                                   valueText(n.value)));
            },
            [&](const LLiteralTest& n) {
                constexpr std::array modes = {"scalar", "string", "deep", "unit"};
                line(level, joined("test equal ", modes[static_cast<std::size_t>(n.mode)], " ",
                                   valueText(n.value), " on ", typeText(n.type)));
                dumpLowered(level + 1, n.literal);
            },
            [&](const LBindValue& n) {
                line(level, joined("bind ", localText(n.local), " = ", valueText(n.value)));
            },
            [&](const LFault& n) { dumpLoweredFault(level, n); },
        },
        op);
}

// The vows an amends block reads as slots, then each lowered vow item
void IRDumper::dumpLoweredAmends(int level, const LAmendBody& body) {
    line(level, "lowered");
    for (const LocalId vow : body.vows) {
        line(level + 1, joined("vow slot ", localText(vow)));
    }
    for (const LAmendStore& item : body.items) {
        line(level + 1, joined("store vow ", decimal(item.vow), " deep copy"));
        dumpLowered(level + 2, item.value);
    }
}

}  // namespace geas
