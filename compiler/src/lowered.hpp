// The lowered body layer of the contract IR. Every pledge, clause, and
// remedy body, every amends vows function, and every expression of a lowered
// course is a tree of the explicit operations below, built once by the body
// lowering, see lowerbody.hpp. Each expression node carries the lowered type
// of the value it makes, and every operation a Geas body only implies is a
// node of its own: the deep copy a binding takes, the copy home of a value
// another instance owns, the checked integer operations and their faults,
// the bounds checked index, the map lookup, the test and early return of a
// `?`, the tag tests, payload reads, and bindings of a match, the short
// circuit, and every runtime call a body makes.
//
// The line a backend reads to is that it never needs a Geas type rule. It
// spells each node in its own target, the ABI tag and union field of a
// node's type being representation, and walks children in the order the
// node lists them, which is the order they run in. Names are resolved to
// locals, slots, table rows, and literal names; what is left for a backend
// is the frame its target gives a body and how it names its temporaries
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "astnode.hpp"
#include "types.hpp"

namespace geas {

using LExprId = NodeId<struct LExprTag>;
using LStmtId = NodeId<struct LStmtTag>;
using LBlockId = NodeId<struct LBlockTag>;
using LPlaceId = NodeId<struct LPlaceTag>;
using LocalId = NodeId<struct LocalTag>;

// Where a local lives: a parameter of the frame by its index, a vow slot of
// an amends vows function by its index, or a binding the body makes, a let,
// a loop variable, a pattern binding, or an irrefutable arm's name for the
// scrutinee itself
enum class LLocalKind { Param, VowSlot, Let, Loop, Bind, Alias };

struct LLocal {
    std::string name;
    TyId type;
    LLocalKind kind;
    std::int64_t index = 0;
};

// A build fault the lowering met, raised by the backend at the point it
// reaches the node so the faults keep their order among the descriptor's.
// operands are the values lowered before the construct was refused, each
// lowered for the faults it carries of its own
struct LFault {
    std::int64_t lo;
    std::int64_t hi;
    std::string message;
    std::vector<LExprId> operands;
};

// Literals. An integer, a duration in milliseconds, and a size are one
// Integer; a Char is its scalar, a Bool zero or one, and a Float keeps its
// source spelling. A String carries its decoded bytes
enum class LLiteralKind { Integer, Scalar, Float, Bool };

struct LLiteral {
    LLiteralKind kind;
    std::int64_t value = 0;
    std::string spelling;
};

struct LString {
    std::string bytes;
};

// The one Unit value, and the empty Option, both a tag and nothing else
struct LUnit {};
struct LNone {};

// Reads that make no copy: a local, a course frame slot, a vow of the
// running instance borrowed through the runtime, a slot of the parked
// version's vows in an amends vows function, and now() in a course
struct LLocalRead { LocalId local; };
struct LSlotRead { std::int32_t slot; };
struct LVowRead { std::string name; };
struct LPriorVow { std::int64_t index; };
struct LNow {};

// The copies. A deep copy gives a value its own instance owned storage, the
// copy in a binding, a slot, or a field takes. A copy home moves a value
// another instance owns, a vow it holds or a pledge answer it returned,
// onto the running instance so it outlives that instance's break
struct LDeepCopy { LExprId value; };
struct LCopyHome { LExprId source; };

// A record or variant field slot, a bounds checked list element, a bounds
// checked byte of a Bytes, and a map lookup, which answers Some around a
// deep copy of the slot on a hit and None on a miss. The two bounds checked
// reads fault GEAS_ERR_TYPE out of range
struct LField { LExprId base; std::int64_t index; };
struct LListIndex { LExprId base; LExprId position; };
struct LBytesIndex { LExprId base; LExprId position; };
struct LMapLookup { LExprId base; LExprId key; };

// Integer arithmetic. Checked: + - * fault on overflow of the node's type,
// / and % on a zero divisor and, when hasLeastGuard, on the least Int over
// minus one; every fault is GEAS_ERR_TYPE. Float is IEEE and never faults
enum class LArithMode { Checked, Float };

struct LArith {
    BinaryOp op;
    LArithMode mode;
    bool hasLeastGuard;
    LExprId lhs;
    LExprId rhs;
};

struct LNegate {
    LArithMode mode;
    LExprId operand;
};

struct LNot { LExprId operand; };

// An ordering on the scalar union field of operand
struct LCompare {
    BinaryOp op;
    TyId operand;
    LExprId lhs;
    LExprId rhs;
};

// Equality by what the operand is: a scalar on its union field, a String
// by bytes, a composite, Bytes, or instance handle structurally, and Unit
// as a constant
enum class LEqualMode { Scalar, String, Deep, Unit };

struct LEqual {
    bool isNegated;
    LEqualMode mode;
    TyId operand;
    LExprId lhs;
    LExprId rhs;
};

struct LConcat {
    bool isBytes;
    LExprId lhs;
    LExprId rhs;
};

// && and ||: rhs runs only when lhs has not decided the answer
struct LShortCircuit {
    bool isAnd;
    LExprId lhs;
    LExprId rhs;
};

// Constructors. A box holds one payload under an Option or a Result tag,
// Option 1 Some, Result 0 Ok and 1 Err. A list declares its element tag
// type, a record fills slots by declaration index, a slot of -1 being a
// value evaluated for a fault and never stored, and a variant stores its
// first fieldCount arguments
enum class LBoxKind { Option, Result };

struct LBox {
    LBoxKind kind;
    int variant;
    LExprId payload;
};

struct LListNew {
    TyId elementTag;
    std::vector<LExprId> items;
};

struct LTupleNew { std::vector<LExprId> items; };

struct LSlotInit {
    std::int64_t slot;
    LExprId value;
};

struct LRecordNew {
    std::int64_t count;
    std::vector<LSlotInit> fields;
};

struct LVariantNew {
    std::int64_t tag;
    std::int64_t fieldCount;
    std::vector<LExprId> args;
};

struct LMapNew { TyId key; };

// The same value seen as the node's type, where only the static type moves:
// a generic Result constructor around its argument
struct LRecast { LExprId value; };

// e?: when operand carries failTag the enclosing body returns it as
// returnAs, its None or its Err seen as the body's own return type, or a
// course ends; otherwise the value is operand's payload
// In a lane of a fork the failure ends that lane alone, endsLane
struct LPropagate {
    LExprId operand;
    std::int64_t failTag;
    TyId returnAs;
    bool endsCourse;
    bool endsLane = false;
};

// Calls. Built in operations of a value, len and the Bytes conversions
enum class LLenMode { List, Map, Bytes };
struct LLen { LLenMode mode; LExprId subject; };

enum class LBytesOp { FromList, Text, ToList };
struct LBytesConvert { LBytesOp op; LExprId subject; };

struct LProcessRun { LExprId command; };

struct LClauseCall {
    std::string clause;
    std::vector<LExprId> args;
};

struct LVowBinding {
    std::string label;
    LExprId value;
};

struct LSign {
    std::string contract;
    std::vector<LVowBinding> bindings;
};

struct LResume {
    std::string contract;
    LExprId dsn;
    LExprId key;
};

// A synchronous fulfill on another instance, by name or through a pledge
// value. The answer belongs to the callee, so the lowering wraps it in a
// copy home. A body never hands a fulfill any refs, so nothing writes back
struct LFulfill {
    LExprId instance;
    std::string pledge;
    std::vector<LExprId> args;
};

struct LFulfillValue {
    LExprId callee;
    std::vector<LExprId> args;
};

struct LPledgeValue {
    LExprId instance;
    std::string pledge;
};

// A vow of another instance, borrowed for the copy home that wraps it
struct LInstanceVow {
    LExprId instance;
    std::string name;
};

enum class LInstanceOp { Break, Status, Park, Partial };

struct LInstanceCall {
    LInstanceOp op;
    LExprId instance;
    std::vector<LExprId> args;
};

struct LSignal {
    LExprId instance;
    std::string signal;
    std::vector<LExprId> args;
};

// The Store. A predicate is already in disjunctive normal form with every
// negation folded into its comparisons, one group per && run; isGrouped
// says it carries more than one group. operands are the key and the row of
// the keyed forms, the row of an insert, and the value of the equality
// query. The schema is the contract's schemas table index
enum class LStoreKind {
    Find,
    Update,
    Delete,
    Insert,
    Count,
    Sum,
    Min,
    Max,
    Avg,
    Where,
    Ordered,
    Page,
    Equal,
};

struct LStoreTerm {
    std::int64_t column;
    BinaryOp op;
    LExprId value;
};

struct LStoreOp {
    LStoreKind kind;
    std::int64_t schema;
    std::vector<LExprId> operands;
    std::vector<std::vector<LStoreTerm>> groups;
    bool isGrouped = false;
    std::int64_t column = -1;
    bool isDescending = false;
    std::optional<LExprId> limit;
    std::optional<LFault> fault;
};

// A match arm's test, a straight line program over the pattern values it
// reads, value 0 being the scrutinee. Tag tests and literal tests leave the
// arm when they fail; payload and field reads open the next value; a bind
// copies a value into its hoisted local. binds lists those locals in the
// order the program assigns them
struct LTagTest { std::int32_t value; std::int64_t tag; };
struct LUnboxRead { std::int32_t value; };
struct LFieldRead { std::int32_t value; std::int64_t index; };

struct LLiteralTest {
    std::int32_t value;
    LEqualMode mode;
    TyId type;
    LExprId literal;
};

struct LBindValue { std::int32_t value; LocalId local; };

using LPatternOp =
    std::variant<LTagTest, LUnboxRead, LFieldRead, LLiteralTest, LBindValue, LFault>;

struct LArmTest {
    bool isIrrefutable = false;
    std::optional<LocalId> alias;
    std::vector<LocalId> binds;
    std::vector<LPatternOp> ops;
};

// An arm body: its statements, then the value it lands in the match result
struct LArm {
    LArmTest test;
    LBlockId block;
    std::optional<LExprId> value;
};

struct LMatch {
    LExprId scrutinee;
    std::vector<LArm> arms;
};

using LExprKind =
    std::variant<LLiteral, LString, LUnit, LNone, LLocalRead, LSlotRead, LVowRead, LPriorVow, LNow,
                 LDeepCopy, LCopyHome, LField, LListIndex, LBytesIndex, LMapLookup, LArith, LNegate,
                 LNot, LCompare, LEqual, LConcat, LShortCircuit, LBox, LListNew, LTupleNew,
                 LRecordNew, LVariantNew, LMapNew, LRecast, LPropagate, LLen, LBytesConvert,
                 LProcessRun, LClauseCall, LSign, LResume, LFulfill, LFulfillValue, LPledgeValue,
                 LInstanceVow, LInstanceCall, LSignal, LStoreOp, LMatch, LFault>;

struct LExpr {
    TyId type;
    LExprKind kind;
};

// Places an assignment writes: a local's own storage, a course frame slot,
// a record field slot, a bounds checked list slot, and a map slot that must
// already hold the key. A faulted place lowers its base and then faults
struct LPlaceLocal { LocalId local; };
struct LPlaceSlot { std::int32_t slot; };
struct LPlaceField { LPlaceId base; std::int64_t index; };
struct LPlaceList { LPlaceId base; LExprId position; };
struct LPlaceMap { LPlaceId base; LExprId key; };

struct LPlaceFault {
    std::optional<LPlaceId> base;
    LFault fault;
};

using LPlaceKind =
    std::variant<LPlaceLocal, LPlaceSlot, LPlaceField, LPlaceList, LPlaceMap, LPlaceFault>;

struct LPlace {
    TyId type;
    LPlaceKind kind;
};

// Statements. A let binds a local to its value; an assignment stores into
// a place, no value when the place faulted; a map set inserts or updates
// the key of the map at place
struct LLet { LocalId local; LExprId value; };
struct LAssign { LPlaceId place; std::optional<LExprId> value; };
struct LMapSet { LPlaceId place; LExprId key; LExprId value; };
struct LReturn { std::optional<LExprId> value; };

struct LIf {
    LExprId condition;
    LBlockId thenBlock;
    std::optional<LBlockId> elseBlock;
};

struct LWhile {
    LExprId condition;
    LBlockId body;
};

// for over a List element by element, or over a Map key by key through its
// flat key value store, the entry count taken before the first pass
struct LFor {
    bool isMap;
    LExprId iterable;
    LocalId variable;
    LBlockId body;
};

struct LBreak {};
struct LContinue {};
struct LEval { LExprId value; };

using LStmt = std::variant<LLet, LAssign, LMapSet, LReturn, LIf, LWhile, LFor, LBreak, LContinue,
                           LEval, LFault>;

struct LBlock {
    std::vector<LStmtId> stmts;
};

// One lowered body: the frame's parameters as locals, its block, and
// whether it runs inside a transactional episode, which the runtime opens
// at the first fulfilled pledge of its subcontract and commits or rolls
// back around the body, so a backend emits nothing for it
struct LBody {
    std::vector<LocalId> params;
    LBlockId block;
    bool isEpisode = false;
};

// One vow item of an amends vows function, copied into slot vow
struct LAmendStore {
    std::int32_t vow;
    LExprId value;
};

struct LAmendBody {
    std::vector<LocalId> vows;
    std::vector<LAmendStore> items;
};

struct LoweredArena {
    std::vector<LExpr> exprs;
    std::vector<LStmt> stmts;
    std::vector<LBlock> blocks;
    std::vector<LPlace> places;
    std::vector<LLocal> locals;

    LExprId add(LExpr expr);
    LStmtId add(LStmt stmt);
    LBlockId add(LBlock block);
    LPlaceId add(LPlace place);
    LocalId add(LLocal local);

    const LExpr& expr(LExprId id) const { return exprs[static_cast<std::size_t>(id.index)]; }
    const LStmt& stmt(LStmtId id) const { return stmts[static_cast<std::size_t>(id.index)]; }
    const LBlock& block(LBlockId id) const { return blocks[static_cast<std::size_t>(id.index)]; }
    const LPlace& place(LPlaceId id) const { return places[static_cast<std::size_t>(id.index)]; }
    const LLocal& local(LocalId id) const { return locals[static_cast<std::size_t>(id.index)]; }
};

}  // namespace geas
