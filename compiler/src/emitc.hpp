// The module C emitter. Given the contract IR it emits one C translation
// unit: a static function per clause, a static thunk per compiled pledge
// body in the uniform frame, a static resumable function per course, the
// vow, pledge, schema, requirements, amends, and type tables, one contract
// descriptor per public contract with its shape hash and version baked in,
// and the single exported geas_module_register. The emitted C includes
// geas/geas.h and nothing else defines a layout.
//
// One CEmitter rides through the module: the finished file, the body of the
// function being spelled, the C name each local of a lowered body was
// given, and the counter fresh temporaries are named from. Bodies arrive
// lowered, see lowered.hpp, every implicit operation already a node, so the
// emitter spells each node as a fixed run of C statements over the
// temporaries of its children, in the order the node lists them, and hands
// back the temporary carrying its value. It decides no copy, check, or
// expansion itself. The codegen goldens pin the text byte for byte, so the
// order temporaries are named in is part of the contract.
// The member functions are spread over the emit*.cpp files by area
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "contracttypes.hpp"
#include "diagnostics.hpp"
#include "ir.hpp"
#include "irlookup.hpp"

namespace geas {

// One translated expression, the C temporary that carries the value and the
// node's type. isPointer marks a borrowed const GeasValue* rather than a
// GeasValue, the vow of another instance a copy home reads
struct CValue {
    std::string name;
    TyId type;
    bool isPointer = false;
};

// A string literal lowered to C, the quoted spelling and the byte length
struct CString {
    std::string literal;
    std::int64_t length;
};

// What the contract descriptor needs to reference the requirements arrays
struct RequirementCounts {
    std::int64_t subs = 0;
    std::int64_t atoms = 0;
    bool hasBlock = false;
    std::int64_t fulfill = 0;
    std::int64_t partial = 0;
    std::int64_t breakLine = 0;
};

/**
 * The stem every static table of one contract is named from: k, the byte
 * length of the contract's name, an underscore, then the name. The length
 * marks where the name ends, so no contract's stem and suffix can spell
 * another contract's symbol, whatever underscores the names carry.
 * @params contract - the contract name
 * @returns {std::string} - the stem, k5_Hello for contract Hello
 */
std::string contractStem(std::string_view contract);

/**
 * The C name of a compiled clause. Clauses are contract private, so the
 * function is static and the name needs no hash or version; the contract's
 * name rides length prefixed the way contractStem spells it, so a clause
 * name can never run into the next contract's.
 * @params contract - the contract name, clause - the clause name
 * @returns {std::string} - the function name
 */
std::string clauseFunctionName(std::string_view contract, std::string_view clause);

/**
 * Whether a contract declares any of the workflow surface its descriptor
 * carries as the tail after sub_flags: a signal, a remedy, a term on any
 * pledge or subcontract, or the term attribute.
 * @params contract - the contract
 * @returns {bool} - true when the descriptor needs the tail
 */
bool hasWorkflowTail(const IRContract& contract);

class CEmitter {
public:
    CEmitter(ModuleIR& ir, std::vector<Diagnostic>& diagnostics);

    /**
     * Emits the whole module.
     * @returns {std::string} - the translation unit, to be thrown away when faults landed in the
     * diagnostics vector the emitter was built with
     */
    std::string emitModule() &&;

private:
    // Shared state and helpers, emitc.cpp
    const BodyArena& bodies() const { return lookup_.bodies(); }
    // The lowered bodies every thunk, clause, course, and vows function reads
    const LoweredArena& lowered() const { return lookup_.ir().lowered; }
    TypeArena& types() const { return lookup_.types(); }
    TyKind kindOf(TyId type) const { return lookup_.kindOf(type); }
    TyNode nodeOf(TyId type) const;
    TyId unknown() const { return types().unknown(); }
    std::string freshName();
    void line(std::string_view text);
    void top(std::string_view text);
    CValue badValue() const;
    std::string newValue();
    void setTag(std::string_view value, std::string_view tag);
    void returnUnlessOk(std::string_view status);
    std::string failExit(std::string_view status) const;
    CString cString(std::string_view body) const;
    CString cBytes(std::string_view raw) const;
    void beginBody();
    void endBody();

    // The module and its contracts, emitmodule.cpp
    void emitContract(const IRContract& contract);
    void emitClausePrototypes(const std::vector<IRClause>& clauses);
    void emitClause(const IRClause& clause);
    void emitThunk(const IRPledge& pledge);
    void emitRegistrar(const std::vector<const IRContract*>& contracts);

    // The descriptor tables, emitdesc.cpp
    void emitSchemas(const IRContract& contract);
    void emitVows(const IRContract& contract);
    std::string scalarConstText(const Expr& expr, TyId type) const;
    std::vector<std::string> vowDefaultTexts(const IRContract& contract);

    // The constant composite vow defaults, emitconst.cpp
    std::string constSymbol(std::string_view stem);
    std::string emitConstSlots(std::string_view stem, const std::vector<std::string>& slots);
    std::string constBoxed(std::string_view stem, ExprId inner, TyId innerType,
                           std::string_view tag, int variant);
    std::string constRecord(std::string_view stem, const RecordLiteral& record);
    std::string constVariant(std::string_view stem, std::string_view name,
                             const std::vector<Argument>& args);
    std::string constList(std::string_view stem, const std::vector<ExprId>& items, TyId type);
    std::string constTuple(std::string_view stem, const std::vector<ExprId>& items, TyId type);
    std::string constWrap(std::string_view stem, const WrapExpr& wrap, TyId type);
    std::string constGeneric(std::string_view stem, const GenericNewExpr& ctor, TyId type);
    std::string constValueText(std::string_view stem, ExprId id, TyId type);
    std::string constLeafText(const Expr& expr, TyId type);
    void emitPledgeTable(const IRContract& contract);
    std::string emitSubFlags(const IRContract& contract);
    void emitAttrTail(const IRContract& contract, std::vector<std::string>& tail);
    std::string emitForeignSymbols(const IRContract& contract);
    std::string emitSymbolTable(std::string_view symbol, const std::vector<const IRAttr*>& rows);
    std::string attrValueText(ExprId value) const;
    void appendAttrEntries(const std::vector<IRAttr>& attrs, std::string_view owner,
                           std::size_t index, std::vector<std::string>& entries) const;
    void emitDescriptor(const IRContract& contract, const RequirementCounts& counts,
                        std::string_view subFlagsRef, const std::vector<std::string>& tail);

    // The workflow tail, emitflow.cpp and emitremedy.cpp
    std::string emitAfterArray(const IRTerms& terms, std::string_view symbol, std::size_t& count);
    std::string emitRetryOnArray(const IRRetry& retry, std::string_view symbol, std::int64_t lo,
                                 std::int64_t hi);
    void appendRetryFields(const IRRetry& retry, std::string_view onSymbol, std::int64_t lo,
                           std::int64_t hi, std::vector<std::string>& fields);
    std::string termEntry(const IRContract& contract, const IRTerms& terms, std::string_view stem,
                          std::int64_t lo, std::int64_t hi);
    std::string emitKinds(const IRContract& contract);
    std::string emitPledgeTerms(const IRContract& contract);
    std::string emitSubTerms(const IRContract& contract);
    void emitFrameChecks(const std::vector<std::string>& params, const CallableSig& sig);
    void emitRemedyThunk(const IRRemedy& remedy);
    std::int64_t remedyTargetIndex(const IRRemedy& remedy) const;
    std::string emitRemedyTable(const IRContract& contract);
    std::vector<std::string> emitWorkflowTail(const IRContract& contract);

    // The requirements surface, emitreq.cpp
    RequirementCounts emitRequirements(const IRContract& contract);
    void emitSubNames(const IRContract& contract);
    void emitAtoms(const IRContract& contract);
    void emitAtomRow(const IRAtom& atom);
    void emitOps(std::string_view tag, const std::vector<IRReqOp>& ops);

    // Statements, blocks, and places, emitstmt.cpp and emitassign.cpp
    void genBlock(LBlockId id);
    void genStmt(LStmtId id);
    void genLet(const LLet& let);
    void genReturn(const LReturn& ret);
    void genIf(const LIf& branch);
    void genWhile(const LWhile& loop);
    void genFor(const LFor& loop);
    void genForBody(const LFor& loop, std::string_view iterable, std::string_view index);
    void genAssign(const LAssign& assign);
    void genMapSet(const LMapSet& set);
    std::optional<std::string> genPlace(LPlaceId id);
    std::optional<std::string> genPlaceKind(const LPlaceKind& kind);
    std::string genListSlot(std::string_view base, LExprId position);
    void genFault(const LFault& fault);

    // Expressions, emitexpr.cpp
    CValue genExpr(LExprId id);
    CValue genExprKind(const LExprKind& kind, TyId type);
    CValue genLiteral(const LLiteral& literal, TyId type);
    CValue genString(const LString& literal);
    CValue genTagged(std::string_view tag, TyId type);
    CValue genVowRead(const LVowRead& read, TyId type);
    CValue genNow();
    CValue genNot(const LNot& negation);
    CValue genCompare(const LCompare& compare);
    CValue genEqual(const LEqual& equal);
    CValue genConcat(const LConcat& concat, TyId type);
    CValue genShortCircuit(const LShortCircuit& circuit);
    CValue genMapNew(const LMapNew& ctor, TyId type);
    CValue genFaultValue(const LFault& fault);

    // Checked integer arithmetic and the copies, emitarith.cpp
    CValue genArith(const LArith& arith, TyId type);
    CValue genNegate(const LNegate& negate, TyId type);
    void genCheckedArithmetic(const LArith& arith, const CValue& lhs, const CValue& rhs,
                              std::string_view field, std::string_view value);
    std::string genDeepCopy(std::string_view source);
    CValue genCopyHome(const LCopyHome& copy, TyId type);

    // Constructors and reads, emitvalue.cpp
    CValue genBox(const LBox& box, TyId type);
    CValue genListNew(const LListNew& list, TyId type);
    CValue genTupleNew(const LTupleNew& tuple, TyId type);
    CValue genRecordNew(const LRecordNew& record, TyId type);
    std::string genFieldArray(std::size_t count);
    void adoptFieldArray(std::string_view value, std::string_view array, std::size_t count);
    CValue genVariantNew(const LVariantNew& variant, TyId type);
    CValue genField(const LField& field, TyId type);
    CValue genListIndex(const LListIndex& index, TyId type);
    CValue genBytesIndex(const LBytesIndex& index, TyId type);
    CValue genMapLookup(const LMapLookup& lookup, TyId type);
    CValue genPropagate(const LPropagate& propagate, TyId type);

    // Calls, emitcall.cpp and emitpledgevalue.cpp
    std::vector<CValue> genArgs(const std::vector<LExprId>& args);
    std::string genValueArray(const std::vector<CValue>& values);
    CValue genLen(const LLen& len, TyId type);
    CValue genBytesConvert(const LBytesConvert& convert, TyId type);
    CValue genProcessRun(const LProcessRun& run, TyId type);
    CValue genClauseCall(const LClauseCall& call, TyId type);
    CValue genSign(const LSign& sign, TyId type);
    std::string genVowBindings(const LSign& sign);
    CValue genResume(const LResume& resume, TyId type);
    CValue genInstanceHandle(std::string_view instance, TyId type);
    CValue genFulfill(const LFulfill& fulfill, TyId type);
    CValue genInstanceCall(const LInstanceCall& call, TyId type);
    CValue genSignal(const LSignal& signal, TyId type);
    CValue genInstanceVow(const LInstanceVow& read);
    CValue genPledgeValue(const LPledgeValue& value, TyId type);
    CValue genFulfillValue(const LFulfillValue& fulfill, TyId type);

    // The Store operations, emitstore.cpp and emitstorequery.cpp
    CValue genStoreOp(const LStoreOp& op, TyId type);
    void genStoreBody(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                      std::string_view status);
    std::string genStoreKeyed(const LStoreOp& op, std::string_view schemaRef, std::string_view out);
    std::string genStoreGrouped(const LStoreOp& op, std::string_view head, std::string_view out);
    std::string genStoreAggregate(const LStoreOp& op, std::string_view schemaRef,
                                  std::string_view out);
    void genStoreQuery(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                       std::string_view status);
    std::string genStorePage(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                             std::string_view status);
    void genStoreSelect(const LStoreOp& op, std::string_view schemaRef, std::string_view out,
                        std::string_view status, std::string_view limitRef);
    std::string genStoreTerm(const LStoreTerm& term);
    std::string genTermArray(const std::vector<LStoreTerm>& terms);
    void emitInitArray(std::string_view declaration, std::string_view array,
                       const std::vector<std::string>& items);
    std::string genGroupArrays(const LStoreOp& op, std::string& lengths);

    // Match, emitmatch.cpp
    CValue genMatch(const LMatch& match, TyId type);
    void genArms(const std::vector<LArm>& arms, const CValue& scrutinee, std::string_view result,
                 std::size_t index);
    void genArmBody(const LArm& arm, std::string_view result);
    void nameBinds(const LArmTest& test);
    void genArmTest(const LArmTest& test, std::string_view scrutinee, std::string_view hit);
    void genPatternOp(const LPatternOp& op, std::vector<std::string>& values);

    // Locals, emitc.cpp
    std::string localName(LocalId local) const;
    void bindLocal(LocalId local, std::string name);

    // The course, emitcourse.cpp, emitcoursestep.cpp, and emitcoursematch.cpp
    std::string emitCourse(const IRContract& contract);
    void emitCourseDispatch(const std::vector<LCourseOp>& ops);
    std::vector<std::string> emitCourseLanes(const IRCourse& course, std::string_view function);
    void genCourseFork(const LCourseStep& step);
    void genCourseOp(const LCourseOp& op);
    void genCourseStore(const LCourseStore& store);
    void genCourseCheck(const LCourseCheck& check);
    void genCourseEval(const LCourseEval& evaluate);
    void genCourseBranch(const LCourseBranch& branch);
    void genCourseForNext(const LCourseForNext& loop);
    void courseLabel(std::string_view name);
    void openCourseBlock();
    void closeCourseBlock();
    std::string slotText(std::int32_t slot) const;
    void genCourseResume(const LCourseStep& step);
    void genCourseCall(const LCourseStep& step);
    void genCourseAwait(const LCourseStep& step);
    void genCourseSleep(const LCourseStep& step);
    std::string genCourseArmTable(const LCourseStep& step);
    void genCourseSelect(const LCourseStep& step);
    std::string genCourseCallTable(const LCourseStep& step);
    void genCourseTogether(const LCourseStep& step);
    std::string genCourseArgs(const std::vector<LExprId>& args);
    std::string genReadyFlag();
    void suspendUnlessReady(std::string_view ready);
    void genCourseMatch(const LCourseMatch& match);
    void genCourseSelectDispatch(const LCourseSelect& select);
    void genCourseArm(const LCourseMatchArm& arm, const CValue& value);
    void genCourseStores(const std::vector<LCourseStore>& stores);
    void genCourseNoArm();
    std::string emitCourseTail(const IRContract& contract, std::string_view function);

    // The amends table, emitamends.cpp
    std::string emitAmends(const IRContract& contract);
    std::string emitAmendEntry(const IRContract& contract, const IRAmends& amends);
    std::string emitAmendNames(std::string_view symbol, const std::vector<std::string>& names);
    std::string emitAmendMap(std::string_view symbol, const std::vector<std::int32_t>& map);
    std::string emitAmendLatches(std::string_view symbol, const IRAmends& amends);
    std::string emitAmendVows(const IRContract& contract, const IRAmends& amends,
                              std::string_view symbol);
    void emitAmendVowsFrame(const IRContract& contract, const IRAmends& amends,
                            std::string_view symbol);
    void genAmendStore(const LAmendStore& item);

    // The type table, emittypes.cpp
    std::string emitTypeTables(const IRContract& contract);
    void emitTypeKids(std::string_view stem, const ContractTypes& types);
    std::string emitTypeVariants(std::string_view stem, std::size_t index,
                                 const TypeTableNode& node);
    std::string emitTypeNodes(std::string_view stem, const ContractTypes& types);
    std::string emitItemTypes(std::string_view stem, const std::vector<TypeTableItem>& items);
    std::string emitVowTypes(std::string_view symbol, const std::vector<std::uint32_t>& vows);

    IRLookup lookup_;
    std::string out_;
    std::string body_;
    std::vector<std::string> localNames_;
    std::int64_t nextTemporary_ = 0;
    std::int64_t nextConstant_ = 0;
    int indent_ = 0;
    const IRContract* contract_ = nullptr;
    const LoweredCourse* course_ = nullptr;
    // The lane functions of the course being emitted, by lane index
    std::vector<std::string> laneFunctions_;
    std::vector<std::size_t> courseBlockMarks_;
};

}  // namespace geas
