// The dump-ir writer, internal to the irdump*.cpp files. Two spaces of
// indentation a level, one node a line. A typed node ends in ": Type",
// and an expression the checker gave a use beyond its syntax ends in that
// use in brackets
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "ir.hpp"

namespace geas {

class IRDumper {
public:
    explicit IRDumper(const ModuleIR& ir) : ir_{ir} {}

    std::string run() &&;

private:
    // The module layer and one contract's items, irdump.cpp
    void line(int level, std::string_view text);
    std::string typeText(TyId type) const;
    std::string fieldsText(const std::vector<FieldSig>& fields) const;
    std::string signatureText(const std::vector<std::string>& params,
                              const CallableSig& sig) const;
    void dumpRecords();
    void dumpSums();
    void dumpGlobals();
    void dumpContract(const IRContract& contract);
    void dumpHeader(const IRContract& contract);
    void dumpAttrs(int level, const std::vector<IRAttr>& attrs);
    void dumpTerms(int level, const IRTerms& terms);
    void dumpVows(const IRContract& contract);
    void dumpPledges(const IRContract& contract);
    void dumpSignals(const IRContract& contract);
    void dumpSubs(const IRContract& contract);
    void dumpRemedies(const IRContract& contract);
    void dumpClauses(const IRContract& contract);
    void dumpSchemas(const IRContract& contract);
    void dumpMembers(const IRContract& contract);
    void dumpOptionalBody(int level, const std::optional<LBody>& body);

    // Requirements, amends, the type table, and the course, irdumpdesc.cpp
    void dumpRequirements(const IRRequirements& requirements);
    void dumpProgram(std::string_view label, const std::vector<IRReqOp>& ops);
    void dumpAmends(const IRAmends& amends);
    void dumpTypeTable(const ContractTypes& types);
    void dumpCourse(const IRContract& contract);

    // The body layer, irdumpbody.cpp
    std::string usedText(ExprId id) const;
    std::string exprHead(const Expr& expr) const;
    void dumpBlock(int level, BlockId block);
    void dumpStmt(int level, StmtId stmt);
    void dumpExpr(int level, ExprId expr);
    void dumpExprChildren(int level, const Expr& expr);
    void dumpArgs(int level, const std::vector<Argument>& args);
    void dumpMatch(int level, const MatchExpr& match);
    void dumpSelect(int level, const SelectExpr& select);
    void dumpArmBody(int level, const ArmBody& body);
    void dumpPattern(int level, PatternId pattern);

    // The lowered body layer, irdumplowered.cpp and irdumploweredstmt.cpp
    std::string localText(LocalId local) const;
    std::string loweredHead(const LExprKind& kind) const;
    void dumpLowered(int level, LExprId expr);
    void dumpLoweredList(int level, const std::vector<LExprId>& items);
    void dumpLoweredChildren(int level, const LExprKind& kind);
    void dumpStoreOp(int level, const LStoreOp& op);
    void dumpLoweredBody(int level, const LBody& body);
    void dumpLoweredBlock(int level, LBlockId block);
    void dumpLoweredStmt(int level, LStmtId stmt);
    void dumpLoweredFault(int level, const LFault& fault);
    void dumpPlace(int level, LPlaceId place);
    void dumpLoweredMatch(int level, const LMatch& match);
    void dumpArmTest(int level, const LArmTest& test);
    void dumpPatternOp(int level, const LPatternOp& op, std::int32_t& opened);
    void dumpLoweredAmends(int level, const LAmendBody& body);

    // The lowered course ops, irdumpcourseops.cpp
    void dumpCourseOps(int level, const std::vector<LCourseOp>& ops);
    void dumpCourseLanes(int level, const std::vector<LCourseLane>& lanes);
    void dumpCourseOp(int level, const LCourseOp& op);
    void dumpCourseStore(int level, const LCourseStore& store);
    void dumpCourseStep(int level, const LCourseStep& step);
    void dumpCourseArm(int level, const LCourseMatchArm& arm);
    void dumpCourseSelect(int level, const LCourseSelect& select);

    const ModuleIR& ir_;
    std::string out_;
};

// The listing's spelling of a few small values, shared by the irdump files
std::string_view wrapName(WrapKind kind);
std::string listText(const std::vector<std::int32_t>& values);

}  // namespace geas
