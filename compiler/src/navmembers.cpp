// The contract side of the name index's declarations: a contract, its
// members, the pledges and signals of its subcontracts, and its schemas,
// see navbuilder.hpp. A contract's member table holds the contract
// namespace first and the members of its named subcontracts after, the
// order the resolver reaches a pledge or a signal by name
#include "navbuilder.hpp"
#include "overloaded.hpp"

namespace geas::nav {

namespace {

std::string inContract(std::string_view contract) {
    return "in contract `" + std::string{contract} + "`";
}

}  // namespace

void Builder::collectContract(const ContractDecl& contract) {
    const int name = view_.findName(contract.lo, contract.hi, contract.name);
    if (name < 0) {
        return;
    }
    const int start = view_.firstAtOrAfter(contract.lo);
    const int id = addDecl(DeclKind::Contract, contract.name, name,
                           view_.lineSignature(start, true), {}, start);
    globals_.emplace(contract.name, id);
    contracts_.emplace(contract.name, &contract);
    int open = name + 1;
    while (open < view_.count() && view_.kind(open) != TokenKind::LBrace) {
        ++open;
    }
    const int close = view_.closerOf(open);
    if (close >= 0 && close < view_.count()) {
        extents_.push_back(
            ContractExtent{contract.lo, view_.tokens()[static_cast<std::size_t>(close)].hi,
                           &contract});
    }
    NameTable& members = members_[&contract];
    owner_ = id;
    for (const Member& member : contract.members) {
        collectMember(contract, member, members);
    }
    owner_ = -1;
}

// A pledge, clause, signal, or remedy: its line, and its parameters
int Builder::collectCallable(DeclKind kind, std::string_view name, std::int64_t lo,
                             std::int64_t hi, const std::string& owner) {
    const int token = view_.findName(lo, hi, name);
    const int start = view_.firstAtOrAfter(lo);
    const int id = addDecl(kind, name, token, view_.lineSignature(start, false), owner, start);
    collectParams(id, token, "parameter of `" + std::string{name} + "`");
    return id;
}

void Builder::collectMember(const ContractDecl& contract, const Member& member,
                            NameTable& members) {
    const std::string owner = inContract(contract.name);
    const auto callable = [&](DeclKind kind, const auto& decl) {
        const int id = collectCallable(kind, decl.name, decl.lo, decl.hi, owner);
        declOf_.emplace(&decl, id);
        members.emplace(decl.name, id);
    };
    std::visit(Overloaded{
                   [&](const VowDecl& d) {
                       const int start = view_.firstAtOrAfter(d.lo);
                       members.emplace(d.name, addDecl(DeclKind::Vow, d.name,
                                                       view_.findName(d.lo, d.hi, d.name),
                                                       view_.lineSignature(start, false), owner,
                                                       start));
                   },
                   [&](const PledgeDecl& d) { callable(DeclKind::Pledge, d); },
                   [&](const ClauseDecl& d) { callable(DeclKind::Clause, d); },
                   [&](const SignalDecl& d) { callable(DeclKind::Signal, d); },
                   [&](const RemedyDecl& d) { callable(DeclKind::Remedy, d); },
                   [&](const SubcontractDecl& d) { collectSubcontract(contract, d, members); },
                   [&](const SchemaDecl& d) { collectSchema(contract, d, members); },
                   [](const auto&) {},
               },
               member);
}

void Builder::collectSubcontract(const ContractDecl& contract, const SubcontractDecl& sub,
                                 NameTable& members) {
    std::string owner = inContract(contract.name);
    const int contractOwner = owner_;
    if (sub.name) {
        const int start = view_.firstAtOrAfter(sub.lo);
        const int id = addDecl(DeclKind::Subcontract, *sub.name,
                               view_.findName(sub.lo, sub.hi, *sub.name),
                               view_.lineSignature(start, false), owner, start);
        members.emplace(*sub.name, id);
        owner = "in subcontract `" + *sub.name + "` of `" + contract.name + "`";
        owner_ = id >= 0 ? id : owner_;
    }
    for (const SubMember& member : sub.members) {
        std::visit(
            [&](const auto& d) {
                const DeclKind kind = std::is_same_v<std::decay_t<decltype(d)>, PledgeDecl>
                                          ? DeclKind::Pledge
                                          : DeclKind::Signal;
                const int id = collectCallable(kind, d.name, d.lo, d.hi, owner);
                declOf_.emplace(&d, id);
                members.emplace(d.name, id);
            },
            member);
    }
    owner_ = contractOwner;
}

// A schema is a member of its contract and the row type every Store call
// on it reads, so its name is global too and its columns are fields
void Builder::collectSchema(const ContractDecl& contract, const SchemaDecl& schema,
                            NameTable& members) {
    const int name = view_.findName(schema.lo, schema.hi, schema.name);
    if (name < 0) {
        return;
    }
    const std::vector<std::string> columns =
        collectFields(name, schema.columns, DeclKind::Column, schema.name);
    std::string signature = "schema " + schema.name + " {";
    for (std::size_t i = 0; i < columns.size(); ++i) {
        signature.append(i == 0 ? " " : ", ").append(columns[i]);
    }
    signature.append(" }");
    const int start = view_.firstAtOrAfter(schema.lo);
    const int id = addDecl(DeclKind::Schema, schema.name, name, signature,
                           inContract(contract.name), start);
    adoptTable(schema.name, id);
    members.emplace(schema.name, id);
    globals_.emplace(schema.name, id);
}

}  // namespace geas::nav
