// The descriptor tables of the dump-ir listing, requirements, amends, the
// type table, and the course, and the dump-shape and dump-course listings
// over the same IR, see irdump.hpp
#include "coursedumper.hpp"
#include "emittext.hpp"
#include "hash.hpp"
#include "irdump.hpp"
#include "irdumper.hpp"

namespace geas {

namespace {

std::string_view opName(IRReqOpKind op) {
    switch (op) {
        case IRReqOpKind::Atom: return "atom";
        case IRReqOpKind::Not: return "not";
        case IRReqOpKind::And: return "and";
        case IRReqOpKind::Or: return "or";
    }
    return "or";
}

std::string_view latchName(IRLatchState state) {
    switch (state) {
        case IRLatchState::Fulfilled: return "fulfilled";
        case IRLatchState::Pending: return "pending";
        case IRLatchState::Broken: return "broken";
    }
    return "pending";
}

std::string indexText(std::uint32_t index) {
    return index == noTypeIndex ? std::string{"none"} : decimal(index);
}

std::string indicesText(const std::vector<std::uint32_t>& indices) {
    std::string out{"["};
    for (std::size_t i = 0; i < indices.size(); ++i) {
        out.append(joined(i > 0 ? ", " : "", indexText(indices[i])));
    }
    return out + "]";
}

std::string itemText(const TypeTableItem& item) {
    return joined(indicesText(item.params), " -> ", indexText(item.ret));
}

}  // namespace

// The atoms, then the three postfix programs
void IRDumper::dumpRequirements(const IRRequirements& requirements) {
    line(2, requirements.hasBlock ? "requirements written" : "requirements default");
    for (std::size_t i = 0; i < requirements.atoms.size(); ++i) {
        const IRAtom& atom = requirements.atoms[i];
        line(3, joined("atom ", decimal(static_cast<std::int64_t>(i)), " ",
                       atom.name.value_or("(anonymous)"),
                       atom.kind == IRAtomKind::Broken ? " broken" : " fulfilled", " sub ",
                       decimal(atom.sub), " row ", decimal(atom.pledge),
                       atom.isResolved ? "" : " unresolved"));
    }
    dumpProgram("fulfill", requirements.fulfill);
    dumpProgram("partial", requirements.partial);
    dumpProgram("break", requirements.breakLine);
}

void IRDumper::dumpProgram(std::string_view label, const std::vector<IRReqOp>& ops) {
    std::string text{label};
    for (const IRReqOp& op : ops) {
        text.append(joined(" ", opName(op.op)));
        if (op.op == IRReqOpKind::Atom) {
            text.append(joined(" ", decimal(op.atom)));
        }
    }
    line(3, text);
}

// One amends block: N's shape hash, the four maps, the seeds, the vow items
void IRDumper::dumpAmends(const IRAmends& amends) {
    line(2, joined("amends ", decimal(amends.version), " from shape hash 0x",
                   hashHex16(amends.from.shapeHash),
                   amends.isCourseRestarted ? " restart course" : ""));
    line(3, joined("vow map ", listText(amends.vowMap)));
    line(3, joined("item map ", listText(amends.itemMap)));
    line(3, joined("sub map ", listText(amends.subMap)));
    line(3, joined("remedy map ", listText(amends.remedyMap)));
    for (const IRLatchSeed& seed : amends.seeds) {
        line(3, joined("latch row ", decimal(seed.item), " ", latchName(seed.state)));
    }
    for (std::size_t i = 0; i < amends.priorVowTypes.size(); ++i) {
        line(3, joined("prior vow ", amends.from.vows[i].name, ": ",
                       typeText(amends.priorVowTypes[i])));
    }
    for (const IRAmendVow& vow : amends.vows) {
        line(3, joined("vow ", decimal(vow.vow)));
        dumpExpr(4, vow.value);
    }
}

// The nodes the checked boundary walks, then each table's indices into them
void IRDumper::dumpTypeTable(const ContractTypes& types) {
    line(2, "types");
    for (std::size_t i = 0; i < types.nodes.size(); ++i) {
        const TypeTableNode& node = types.nodes[i];
        line(3, joined("node ", decimal(static_cast<std::int64_t>(i)), " ", node.tag,
                       node.name.empty() ? "" : " ", node.name, " ", indicesText(node.kids)));
        for (const TypeTableVariant& variant : node.variants) {
            line(4, joined("variant ", variant.name, " ", indicesText(variant.fields)));
        }
    }
    for (const TypeTableItem& item : types.items) {
        line(3, joined("item ", itemText(item)));
    }
    line(3, joined("vows ", indicesText(types.vows)));
    for (const TypeTableItem& remedy : types.remedies) {
        line(3, joined("remedy ", itemText(remedy)));
    }
    line(3, joined("course slots ", indicesText(types.courseSlots)));
}

// The lowered course, the same listing dump-course prints
void IRDumper::dumpCourse(const IRContract& contract) {
    if (!contract.course) {
        return;
    }
    line(2, joined("course ", decimal(contract.course->lo), " ", decimal(contract.course->hi)));
    out_.append(CourseDumper{contract.course->lowered, ir_.types}.run(contract.name));
}

std::string dumpShapes(const ModuleIR& ir) {
    std::string out;
    for (const IRContract& contract : ir.contracts) {
        if (contract.isInternal) {
            continue;
        }
        const std::string& name = contract.name;
        out.append(joined("// shape ", name, " v", decimal(contract.version), ": ", contract.shape,
                          "\n"));
        out.append(joined("#define GEAS_HASH_", name, " 0x", hashHex16(contract.shapeHash),
                          "ULL\n"));
        for (const IRPledge& pledge : contract.pledges) {
            out.append(joined("#define GEAS_MANGLED_", name, "_", pledge.name, " \"",
                              pledge.mangled, "\"\n"));
        }
        for (const IRRemedy& remedy : contract.remedies) {
            out.append(joined("#define GEAS_MANGLED_", name, "_", remedy.name, " \"",
                              remedy.mangled, "\"\n"));
        }
    }
    return out;
}

std::string dumpCourses(const ModuleIR& ir) {
    std::string result = "Courses [\n";
    for (const IRContract& contract : ir.contracts) {
        if (contract.course) {
            result += CourseDumper{contract.course->lowered, ir.types}.run(contract.name);
        }
    }
    return result + "]\n";
}

}  // namespace geas
