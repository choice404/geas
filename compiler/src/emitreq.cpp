// The requirements surface of one contract. The descriptor grows three
// pieces here: the subs table naming every subcontract in declaration
// order, the atom table, and one postfix program per policy line, all of it
// lowered by the IR builder, see IRRequirements in ir.hpp. A line the
// source did not write emits no array; length zero is the runtime's
// constant false
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

std::string_view opName(IRReqOpKind op) {
    switch (op) {
        case IRReqOpKind::Atom: return "GEAS_REQ_ATOM";
        case IRReqOpKind::Not: return "GEAS_REQ_NOT";
        case IRReqOpKind::And: return "GEAS_REQ_AND";
        case IRReqOpKind::Or: return "GEAS_REQ_OR";
    }
    return "GEAS_REQ_OR";
}

std::string_view atomKindName(IRAtomKind kind) {
    return kind == IRAtomKind::Broken ? "GEAS_ATOM_BROKEN" : "GEAS_ATOM_FULFILLED";
}

std::int64_t sizeOf(const std::vector<IRReqOp>& ops) {
    return static_cast<std::int64_t>(ops.size());
}

}  // namespace

// The whole requirements surface of one contract: the subs table, the atom
// table, then the three programs
RequirementCounts CEmitter::emitRequirements(const IRContract& contract) {
    emitSubNames(contract);
    const IRRequirements& requirements = contract.requirements;
    emitAtoms(contract);
    emitOps("rf", requirements.fulfill);
    emitOps("rp", requirements.partial);
    emitOps("rb", requirements.breakLine);
    return RequirementCounts{static_cast<std::int64_t>(contract.subs.size()),
                             static_cast<std::int64_t>(requirements.atoms.size()),
                             requirements.hasBlock,
                             sizeOf(requirements.fulfill),
                             sizeOf(requirements.partial),
                             sizeOf(requirements.breakLine)};
}

void CEmitter::emitSubNames(const IRContract& contract) {
    if (contract.subs.empty()) {
        return;
    }
    top(joined("static const char* const ", contractStem(contract.name), "_subs[] = {"));
    for (const IRSub& sub : contract.subs) {
        top(sub.name ? joined("    \"", *sub.name, "\",") : std::string{"    NULL,"});
    }
    top("};");
    top("");
}

void CEmitter::emitAtoms(const IRContract& contract) {
    if (contract.requirements.atoms.empty()) {
        return;
    }
    top(joined("static const GeasReqAtom ", contractStem(contract.name), "_atoms[] = {"));
    for (const IRAtom& atom : contract.requirements.atoms) {
        emitAtomRow(atom);
    }
    top("};");
    top("");
}

// One emitted atom row: the item's name as a C literal or NULL for an
// anonymous subcontract, the latch the atom tests, and the indices. An atom
// the builder could not place is a compiler fault worth a build error
void CEmitter::emitAtomRow(const IRAtom& atom) {
    if (!atom.isResolved) {
        lookup_.fault(atom.lo, atom.hi,
                      joined("codegen: requirements atom '", atom.name.value_or(""),
                             "' did not resolve to an item"));
    }
    const std::string spelled = atom.name ? joined("\"", *atom.name, "\"") : std::string{"NULL"};
    top(joined("    { ", spelled, ", ", atomKindName(atom.kind), ", ", decimal(atom.sub), ", ",
               decimal(atom.pledge), " },"));
}

// One emitted postfix program, nothing for an empty one
void CEmitter::emitOps(std::string_view tag, const std::vector<IRReqOp>& ops) {
    if (ops.empty()) {
        return;
    }
    top(joined("static const GeasReqOp ", contractStem(contract_->name), "_", tag, "[] = {"));
    for (const IRReqOp& op : ops) {
        top(joined("    { ", opName(op.op), ", ", decimal(op.atom), " },"));
    }
    top("};");
    top("");
}

}  // namespace geas
