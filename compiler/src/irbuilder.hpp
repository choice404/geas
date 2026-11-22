// Internal state of the IR builder, shared by irbuild.cpp,
// irbuildcontract.cpp, and irbuildreq.cpp
#pragma once

#include <unordered_map>
#include <vector>

#include "check.hpp"
#include "ir.hpp"

namespace geas {

class IRBuilder {
public:
    explicit IRBuilder(CheckedProgram& checked);

    ModuleIR run() &&;

private:
    // The module layer, irbuild.cpp
    void buildSource();
    void buildRecords();
    void buildSums();
    void buildGlobals();
    void buildAnnotations();
    int packageAt(std::int64_t offset) const;
    std::int64_t variantTag(const std::string& name) const;
    void buildTypeTables();

    // One contract, irbuildcontract.cpp
    IRContract buildContract(ContractShape& shape);
    void addItems(const ContractShape& shape, IRContract& contract) const;
    IRPledge pledgeOf(const ContractShape& shape, const PledgeShape& pledge) const;
    IRSignal signalOf(const ContractShape& shape, const SignalShape& signal) const;
    IRRemedy remedyOf(const ContractShape& shape, const RemedyShape& remedy) const;
    IRTerms termsOf(const ContractShape& shape, const std::vector<Term>& terms) const;
    IRItemRef itemRefOf(const ContractShape& shape, const OrderTarget& target) const;
    IRRetry retryOf(const RetryTerm& retry) const;
    std::vector<IRAttr> attrsOf(const std::vector<Attr>& attrs, AttrTarget target) const;
    void addMembers(const ContractShape& shape, IRContract& contract) const;
    std::int32_t memberIndex(const ContractShape& shape, const IRContract& contract,
                             const MemberEntry& entry) const;
    std::int32_t pledgeIndex(const ContractShape& shape, const PledgeDecl* pledge) const;
    std::int32_t signalIndex(const ContractShape& shape, const SignalDecl* signal) const;

    // Requirements, amends, and the course, irbuildreq.cpp
    IRRequirements requirementsOf(const ContractShape& shape) const;
    IRRequirements sourceBlock(const ContractShape& shape) const;
    IRRequirements defaultBlock(const ContractShape& shape) const;
    IRAtom sourceAtom(const ContractShape& shape, const std::string& name) const;
    void postfixOf(ReqId id, const ContractShape& shape, std::vector<IRReqOp>& ops) const;
    std::vector<IRAmends> amendsOf(const ContractShape& shape);
    IRAmends amendOf(const ContractShape& shape, const AmendsDecl& amends, const AmendPlan& plan);

    CheckedProgram& checked_;
    ModuleIR ir_;
    std::unordered_map<std::string, std::int32_t> sumIndices_;
    std::unordered_map<const ContractDecl*, std::int32_t> contractIndices_;
};

}  // namespace geas
