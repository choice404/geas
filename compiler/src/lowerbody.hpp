// The body lowering, the pass that turns every checked body into the
// lowered body layer of the IR, see lowered.hpp. It runs last in buildIR,
// over the finished descriptors, and decides every implicit operation a
// body carries: the type each position expects and so the type of every
// literal and empty constructor, where a value is deep copied or copied
// home, which integer operation is checked and how, how a `?` tests and
// returns, how a match expands into tag tests, payload reads, and
// bindings, which runtime call a construct is, and how a Store predicate
// folds into its groups. A construct no backend lowers becomes a fault node
// at the point it was met, never wrong code. The class is spread over the
// lower*.cpp files by area
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ir.hpp"
#include "irlookup.hpp"

namespace geas {

/**
 * Lowers every body of the module into ir.lowered and hangs each one off
 * its pledge, clause, remedy, amends block, or course.
 * @params ir - the finished IR, its descriptors and type tables built
 */
void lowerBodies(ModuleIR& ir);

// One Store predicate comparison before lowering, negations folded in
struct PredicateTerm {
    BinaryOp op;
    ExprId column;
    ExprId value;
};

using PredicateGroups = std::vector<std::vector<PredicateTerm>>;

// A pattern binding found ahead of the test, its name, local, and type
struct HoistedBind {
    std::string name;
    LocalId local;
    TyId type;
};

class BodyLowering {
public:
    explicit BodyLowering(ModuleIR& ir);

    void run();

private:
    // Driver and shared helpers, lowerbody.cpp
    void lowerContract(IRContract& contract);
    LBody lowerFrame(const std::vector<std::string>& params, const CallableSig& sig,
                     BlockId body, TyId ret, std::int64_t lo, std::int64_t hi);
    void lowerAmends(IRContract& contract, IRAmends& amends);
    void beginBody(TyId ret, std::int64_t lo, std::int64_t hi);
    LoweredArena& out() { return ir_.lowered; }
    const BodyArena& arena() const { return course_ != nullptr ? course_->ast : ir_.bodies; }
    TypeArena& types() const { return ir_.types; }
    TyKind kindOf(TyId type) const { return lookup_.kindOf(type); }
    TyNode nodeOf(TyId type) const;
    TyId unknown() const { return types().unknown(); }
    TyId typeOf(LExprId id) const { return out().expr(id).type; }
    LExprId make(TyId type, LExprKind kind);
    LExprId fault(std::int64_t lo, std::int64_t hi, std::string message);
    LExprId unsupported(const Expr& expr, std::string_view what,
                        std::vector<LExprId> operands = {});
    LFault unsupportedFault(std::int64_t lo, std::int64_t hi, std::string_view what) const;
    bool isComposite(TyId type) const;
    LExprId copyOut(LExprId value);
    LExprId copyAs(LExprId value, TyId type);
    void pushScope();
    void popScope();
    LocalId declare(const std::string& name, LLocalKind kind, TyId type, std::int64_t index = 0);
    std::optional<LocalId> lookupLocal(std::string_view name) const;
    LExprId readLocal(LocalId local);
    const LoweredArena& out() const { return ir_.lowered; }

    // Statements and blocks, lowerstmt.cpp
    LBlockId lowerBlock(BlockId id);
    void lowerStmts(const std::vector<StmtId>& stmts, std::vector<LStmtId>& into);
    LStmtId lowerStmt(StmtId id);
    LStmtId lowerLet(const LetStmt& let);
    LStmtId lowerReturn(const ReturnStmt& ret);
    LStmtId lowerIf(const IfStmt& branch);
    LStmtId lowerWhile(const WhileStmt& loop);
    LStmtId lowerFor(const ForStmt& loop);
    LStmtId stmtFault(std::int64_t lo, std::int64_t hi, std::string_view what);

    // Assignment and places, lowerplace.cpp
    LStmtId lowerAssign(const AssignStmt& assign);
    LStmtId lowerIndexAssign(const AssignStmt& assign, const Expr& target, const IndexExpr& index);
    LPlaceId lowerPlace(ExprId id);
    LPlaceId lowerMemberPlace(const Expr& expr, const MemberExpr& member);
    LPlaceId lowerIndexPlace(const Expr& expr, const IndexExpr& index);
    LPlaceId listPlace(LPlaceId base, TyId element, ExprId index);
    LPlaceId placeFault(std::optional<LPlaceId> base, const Expr& expr, std::string_view what);
    TyId placeType(LPlaceId place) const { return out().place(place).type; }

    // Expressions, lowerexpr.cpp
    LExprId lowerExpr(ExprId id, TyId want);
    LExprId lowerExprKind(const Expr& expr, TyId want);
    LExprId lowerInt(const IntLiteral& literal, TyId want);
    LExprId literal(LLiteralKind kind, std::int64_t value, std::string spelling, TyKind type);
    LExprId lowerString(const StringLiteral& literal);
    LExprId lowerIdentifier(const Expr& expr, const Identifier& identifier);
    LExprId lowerVowRead(const IRVow& vow);
    LExprId lowerUnary(const Expr& expr, const UnaryExpr& unary);
    LExprId lowerBinary(const Expr& expr, const BinaryExpr& binary, TyId want);
    LExprId lowerShortCircuit(const BinaryExpr& binary);
    LExprId lowerEquality(const Expr& expr, const BinaryExpr& binary, LExprId lhs, LExprId rhs,
                          TyId operand);
    LExprId lowerArith(const Expr& expr, const BinaryExpr& binary, LExprId lhs, LExprId rhs,
                       TyId operand);
    LExprId lowerMapNew(const MapNewExpr& ctor);
    LExprId lowerWorkflow(const Expr& expr);
    LExprId lowerGenericNew(const Expr& expr, const GenericNewExpr& ctor);
    std::optional<LExprId> courseValue(ExprId id);

    // Constructors and reads, lowervalue.cpp
    LExprId lowerWrap(const WrapExpr& wrap, TyId want);
    LExprId lowerSome(const WrapExpr& wrap, TyId want);
    LExprId lowerOkErr(const WrapExpr& wrap, TyId want);
    LExprId box(LExprId payload, LBoxKind kind, int variant, TyId type);
    LExprId lowerNone(TyId want);
    LExprId lowerList(const std::vector<ExprId>& items, TyId want);
    LExprId lowerTuple(const std::vector<ExprId>& items, TyId want);
    LExprId lowerRecord(const Expr& expr, const RecordLiteral& record);
    LExprId lowerVariant(const Expr& expr, std::string_view name, const std::vector<Argument>& args);
    LExprId lowerMember(const Expr& expr, const MemberExpr& member);
    LExprId lowerInstanceVow(const Expr& expr, const MemberExpr& member, LExprId base);
    LExprId lowerInstancePledgeValue(const Expr& expr, const MemberExpr& member, LExprId base);
    std::optional<LExprId> lowerPriorRead(const Expr& expr, const MemberExpr& member);
    LExprId lowerIndex(const Expr& expr, const IndexExpr& index);
    LExprId lowerQuestion(const Expr& expr, const QuestionExpr& question);

    // Calls, lowercall.cpp
    LExprId lowerCall(const Expr& expr, const CallExpr& call);
    std::optional<LExprId> lowerNamedCall(const Expr& expr, const CallExpr& call,
                                          const Identifier& callee);
    std::optional<LExprId> lowerStaticCall(const Expr& expr, const CallExpr& call,
                                           const MemberExpr& callee);
    LExprId lowerInstanceCall(const Expr& expr, const CallExpr& call, const MemberExpr& callee,
                              LExprId base);
    std::vector<LExprId> lowerArgs(const std::vector<TyId>& params,
                                   const std::vector<Argument>& args);
    LExprId lowerLen(const CallExpr& call);
    LExprId lowerBytesConversion(const CallExpr& call, std::string_view name);
    LExprId lowerProcessCall(const CallExpr& call);
    LExprId lowerClauseCall(const IRClause& clause, const CallExpr& call);
    LExprId lowerSign(const Expr& expr, const CallExpr& call, const IRContract& contract);
    LExprId lowerResume(const Expr& expr, const CallExpr& call, const IRContract& contract);
    LExprId lowerPledgeCall(const Expr& expr, const CallExpr& call, const MemberExpr& callee,
                            LExprId base);
    LExprId lowerPledgeValueCall(const CallExpr& call, LExprId callee);
    LExprId lowerInstanceOp(LInstanceOp op, const CallExpr& call, LExprId base);
    LExprId lowerSignalCall(const CallExpr& call, const IRSignal& signal, LExprId base);

    // The Store, lowerstore.cpp
    LExprId lowerStoreOp(const Expr& expr, const CallExpr& call, std::string_view operation);
    void lowerStoreBody(LStoreOp& op, const CallExpr& call);
    void lowerStoreQuery(LStoreOp& op, const CallExpr& call);
    void lowerStoreAggregate(LStoreOp& op, const CallExpr& call, LStoreKind kind);
    void lowerStoreOrdered(LStoreOp& op, const CallExpr& call, const CallExpr& order,
                           std::string_view direction);
    void lowerStorePage(LStoreOp& op, const CallExpr& call);
    void lowerStoreGroups(LStoreOp& op, ExprId predicate);
    PredicateGroups predicateGroups(ExprId id, bool isNegated) const;
    std::optional<FieldSlot> columnOf(const IRRecord* row, ExprId column) const;
    TyId storeAnswer(const LStoreOp& op, const IRRecord* row) const;

    // Match and patterns, lowermatch.cpp
    LExprId lowerMatch(const MatchExpr& match, TyId want);
    TyId lowerArms(const MatchExpr& match, LExprId scrutinee, std::size_t index, TyId want,
                   std::vector<LArm>& arms);
    TyId lowerArmBody(const MatchArm& arm, const std::vector<HoistedBind>& binds, TyId want,
                      LArm& lowered);
    TyId lowerBlockInto(BlockId id, TyId want, LArm& lowered);
    bool isVariantBind(std::string_view name, TyId scrutinee) const;
    bool isIrrefutable(PatternId id, TyId scrutinee) const;
    TyId wrapInner(WrapKind kind, TyId type) const;
    void collectBinds(PatternId id, TyId scrutinee, std::vector<HoistedBind>& binds);
    std::size_t patternTest(PatternId id, std::int32_t value, TyId type,
                            const std::vector<HoistedBind>& binds, std::size_t cursor,
                            LArmTest& test);
    std::size_t wrapTest(const WrapPattern& wrap, std::int32_t value, TyId type,
                         const std::vector<HoistedBind>& binds, std::size_t cursor, LArmTest& test);
    std::size_t variantTest(const VariantPattern& pattern, std::int32_t value,
                            const std::vector<HoistedBind>& binds, std::size_t cursor,
                            LArmTest& test);
    void literalTest(const LiteralPattern& pattern, std::int32_t value, TyId type, LArmTest& test);
    std::int32_t openValue(LArmTest& test, LPatternOp op);
    LArmTest armTest(PatternId pattern, TyId scrutinee, std::vector<HoistedBind>& binds);

    // The course, lowercourse.cpp and lowercoursestep.cpp
    void lowerCourse(IRCourse& course);
    LCourseOp lowerCourseInstruction(const CourseInstruction& instruction,
                                     const std::unordered_map<std::int32_t, bool>& labels);
    LCourseStore courseStore(CourseSlotId slot, LExprId value);
    LCourseOp lowerCourseStore(const CourseStore& store);
    LCourseOp lowerCourseCheck(const CourseCheckTarget& check);
    LCourseOp lowerCourseEval(const CourseEvaluate& evaluate);
    LCourseOp lowerCourseForNext(const CourseForNext& loop);
    LCourseOp lowerCourseMatch(const CourseMatch& match);
    LCourseOp lowerCourseSelect(const CourseSelect& select);
    LCourseMatchArm lowerCourseArm(PatternId pattern, TyId valueType,
                                   const std::vector<CoursePatternSlot>& bindings,
                                   CourseLabelId target, bool& isCaught);
    LCourseStep lowerCourseStep(const CourseResume& resume);
    bool checkMember(std::uint32_t member, bool isSignal, std::string_view what,
                     std::optional<LFault>& fault) const;
    void lowerCourseCall(const CourseStep& step, LCourseStep& lowered);
    void lowerCourseAwait(const CourseStep& step, LCourseStep& lowered);
    void lowerCourseSleep(const CourseStep& step, LCourseStep& lowered);
    void lowerCourseArms(const CourseStep& step, LCourseStep& lowered);
    void lowerCourseTogether(const CourseStep& step, LCourseStep& lowered);
    void lowerCourseFork(const CourseStep& step, LCourseStep& lowered);
    std::vector<LExprId> lowerCourseArgs(std::uint32_t pledge, const std::vector<ExprId>& args);
    TyId slotType(CourseSlotId slot) const;
    LFault courseFault(std::string message) const;

    ModuleIR& ir_;
    std::vector<Diagnostic> scratch_;
    IRLookup lookup_;
    const IRContract* contract_ = nullptr;
    const LoweredCourse* course_ = nullptr;
    // Set while a lane of a fork lowers, where a fired ? ends the lane alone
    bool isInLane_ = false;
    const IRAmends* amend_ = nullptr;
    std::vector<std::unordered_map<std::string, LocalId>> scopes_;
    TyId returnType_;
    std::int64_t spanLo_ = 0;
    std::int64_t spanHi_ = 0;
};

}  // namespace geas
