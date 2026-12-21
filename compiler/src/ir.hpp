// The contract IR, the one lowered form of a checked program every backend
// reads. The checker settles a program over its syntax tree and its side
// tables; the IR builder, irbuild.hpp, then folds all of it into the values
// below and the tree is dropped, so nothing here points back into the tree,
// the resolver, or the checker.
//
// The IR has three layers. The module layer is the type arena, the declared
// records and sums with their fields and variants already lowered, and one
// global namespace naming each of them. The descriptor layer is one
// IRContract per contract, in declaration order: its vows and their
// defaults, its pledges, subcontracts, signals, and remedies with their
// signatures, mangled names, terms resolved to table indices, and declared
// attributes, the requirements lowered to the postfix programs the runtime
// runs, the amends plans, the type table the checked boundary walks, and the
// shape string, shape hash, and course hash. The body layer is the bodies
// arena: every pledge, clause, and remedy body, every vow default, amends
// vow value, and attribute value, as the checked tree the parser built,
// beside the checker's type and use of every expression and pattern and the
// lowered type of every annotation a body spells. A course carries its own
// lowered state machine, see course.hpp, whose arena reads the same
// annotations.
//
// Spans stay on every node and declaration, and the source map rides along,
// so a backend that faults renders the fault against the file it came from
// the way the front end does
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "amendshape.hpp"
#include "bodyarena.hpp"
#include "contracttypes.hpp"
#include "course.hpp"
#include "diagnostics.hpp"
#include "expruse.hpp"
#include "lowered.hpp"
#include "loweredcourse.hpp"
#include "signature.hpp"
#include "types.hpp"

namespace geas {

// One loaded file and where its text sits in the source buffer
struct IRSourceFile {
    std::string path;
    std::int64_t base;
    std::int64_t length;
};

// The program buffer every span indexes, the first file being the root
struct IRSource {
    std::string text;
    std::vector<IRSourceFile> files;
};

// A declared record or a schema row, its fields in declaration order, and
// the span of its declaration
struct IRRecord {
    std::string name;
    std::vector<FieldSig> fields;
    std::int64_t lo = -1;
    std::int64_t hi = -1;
};

struct IRVariant {
    std::string name;
    std::vector<FieldSig> fields;
};

// A declared sum, its variants in declaration order, which is the order
// their tags are numbered in, and the span of its declaration
struct IRSum {
    std::string name;
    std::vector<IRVariant> variants;
    std::int64_t lo = -1;
    std::int64_t hi = -1;
};

enum class IRGlobalKind { Record, Sum, Variant, Provisional, Contract };

// A global name. index is the record, sum, or contract it names, a variant
// naming its sum with variant its tag, and -1 for a provisional clause set
struct IRGlobal {
    IRGlobalKind kind;
    std::int32_t index;
    std::int32_t variant;
    int package;
};

enum class IRRefKind { Pledge, Sub };

// A row an after term waits on: a pledges table row, signals counted after
// every pledge, or a subcontract by its ordinal. index -1 is a target the
// builder could not place, which a backend reports
struct IRItemRef {
    IRRefKind kind;
    std::int64_t index;
};

// retry INT [every D] [backoff F] [cap D] [on ...], each on variant beside its
// tag in the pledge's error sum, -1 when no sum declares it
struct IRRetry {
    std::int64_t count;
    std::optional<std::int64_t> everyMilliseconds;
    std::optional<std::string> backoff;
    std::optional<std::int64_t> capMilliseconds;
    std::vector<std::string> on;
    std::vector<std::int64_t> onTags;
};

// The terms trailing one declaration, resolved. isWritten says the source
// wrote any term at all; hasAfter that it wrote an after term, whose span
// rides in afterLo and afterHi
struct IRTerms {
    bool isWritten = false;
    std::optional<std::int64_t> withinMilliseconds;
    bool hasAfter = false;
    std::int64_t afterLo = 0;
    std::int64_t afterHi = 0;
    std::vector<IRItemRef> after;
    std::optional<IRRetry> retry;
};

// One attribute as written, its literal value in the bodies arena. isBuiltin
// marks the keys the language reads itself, version and term on a contract
// and abi and symbol on a pledge or remedy, which never reach the declared
// attribute table
struct IRAttr {
    std::string key;
    ExprId value;
    bool isBuiltin;
};

struct IRVow {
    std::string name;
    std::int64_t lo;
    std::int64_t hi;
    TyId type;
    std::optional<ExprId> init;
};

// A pledge, loose or inside the subcontract subOrdinal names, -1 for loose.
// params are the parameter names, their types in sig
struct IRPledge {
    std::string name;
    std::int64_t lo;
    std::int64_t hi;
    int subOrdinal;
    std::vector<std::string> params;
    CallableSig sig;
    std::string signature;
    std::uint64_t sigHash;
    std::string mangled;
    std::optional<BlockId> body;
    IRTerms terms;
    std::vector<IRAttr> attrs;
    std::optional<LBody> lowered;
};

struct IRSignal {
    std::string name;
    std::int64_t lo;
    std::int64_t hi;
    int subOrdinal;
    std::vector<std::string> params;
    CallableSig sig;
    IRTerms terms;
    std::vector<IRAttr> attrs;
};

// A remedy and the pledges table row of the pledge it undoes, -1 when that
// pledge is not in the table. takesValue says the thunk is handed the
// target's Ok value
struct IRRemedy {
    std::string name;
    std::string targetName;
    std::int64_t lo;
    std::int64_t hi;
    std::int64_t target;
    std::optional<std::string> param;
    bool takesValue;
    CallableSig sig;
    std::string signature;
    std::uint64_t sigHash;
    std::string mangled;
    std::optional<BlockId> body;
    IRTerms terms;
    std::vector<IRAttr> attrs;
    std::optional<LBody> lowered;
};

struct IRClause {
    std::string name;
    std::int64_t lo;
    std::int64_t hi;
    std::vector<std::string> params;
    CallableSig sig;
    BlockId body;
    LBody lowered;
};

struct IRSub {
    std::optional<std::string> name;
    std::int64_t lo;
    std::int64_t hi;
    bool isTransactional;
    IRTerms terms;
    std::vector<IRAttr> attrs;
};

// A schema and the record its rows are
struct IRSchema {
    std::string name;
    std::int32_t record;
};

enum class IRAtomKind { Fulfilled, Broken };

// One requirements atom: the item it names, NULL for an anonymous
// subcontract, the latch it tests, and the subs or pledges table index it
// reads, -1 for the other. isResolved false marks a written atom the builder
// could not place, its span the member's
struct IRAtom {
    std::optional<std::string> name;
    IRAtomKind kind;
    std::int64_t sub;
    std::int64_t pledge;
    bool isResolved;
    std::int64_t lo;
    std::int64_t hi;
};

enum class IRReqOpKind { Atom, Not, And, Or };

struct IRReqOp {
    IRReqOpKind op;
    std::int64_t atom;
};

// The requirements lowered: the written block serialized, or the grammar's
// defaults synthesized, each line a postfix program over the atoms. An
// empty line is the runtime's constant false; a contract whose defaults
// outgrow the atom index carries no atoms and the runtime folds its items
// structurally
struct IRRequirements {
    bool hasBlock;
    std::vector<IRAtom> atoms;
    std::vector<IRReqOp> fulfill;
    std::vector<IRReqOp> partial;
    std::vector<IRReqOp> breakLine;
};

enum class IRLatchState { Fulfilled, Pending, Broken };

// The latch seed of an item this version adds, by its pledges table row
struct IRLatchSeed {
    std::int32_t item;
    IRLatchState state;
};

// One vow item of an amends block, the vow by its index here, -1 when this
// version has no vow of that name
struct IRAmendVow {
    std::int32_t vow;
    ExprId value;
};

// One amends N block lowered: the recorded shape of N, one map per table
// from N's index to this version's or -1, the latch seeds, whether the
// course restarts, the vow items in source order, and the type of each of
// N's vows read back into the arena, unset when its code reads back as none
struct IRAmends {
    std::int64_t version;
    std::int64_t lo;
    std::int64_t hi;
    RecordedShape from;
    std::vector<std::int32_t> vowMap;
    std::vector<std::int32_t> itemMap;
    std::vector<std::int32_t> subMap;
    std::vector<std::int32_t> remedyMap;
    std::vector<IRLatchSeed> seeds;
    bool isCourseRestarted;
    bool hasVowItems;
    std::vector<IRAmendVow> vows;
    std::vector<TyId> priorVowTypes;
    LAmendBody lowered;
};

// The course block's span, its lowered state machine, and the state
// machine's instructions over the lowered body layer, one op each
struct IRCourse {
    std::int64_t lo;
    std::int64_t hi;
    LoweredCourse lowered;
    std::vector<LCourseOp> ops;
    std::vector<LCourseLane> lanes;
};

enum class IRMemberKind { Vow, Pledge, Clause, Subcontract, Signal, Remedy };

// A name of the contract namespace and the table entry it names
struct IRMember {
    IRMemberKind kind;
    std::int32_t index;
    bool isLoose;
};

// One contract. members is the contract namespace; pledgesByName and
// signalsByName are what an instance of it answers by name, a member of the
// contract namespace first, then one of any named subcontract in
// declaration order
struct IRContract {
    std::string name;
    bool isInternal;
    int package;
    std::int64_t lo;
    std::int64_t hi;
    std::int64_t version;
    std::optional<std::int64_t> termMilliseconds;
    std::vector<IRAttr> attrs;
    std::vector<IRVow> vows;
    std::vector<IRPledge> pledges;
    std::vector<IRSub> subs;
    std::vector<IRSignal> signals;
    std::vector<IRRemedy> remedies;
    std::vector<IRClause> clauses;
    std::vector<IRSchema> schemas;
    IRRequirements requirements;
    std::optional<IRCourse> course;
    std::vector<IRAmends> amends;
    std::vector<TypeLayout> layouts;
    std::string shape;
    std::uint64_t shapeHash;
    std::uint64_t courseHash;
    RecordedShape recorded;
    ContractTypes types;
    std::vector<Diagnostic> typeFaults;
    std::unordered_map<std::string, IRMember> members;
    std::unordered_map<std::string, std::int32_t> pledgesByName;
    std::unordered_map<std::string, std::int32_t> signalsByName;

    // The contract namespace entry of a name, null when nothing holds it
    const IRMember* member(std::string_view name) const;

    // The pledge or signal an instance answers by name, null for none
    const IRPledge* pledgeNamed(std::string_view name) const;
    const IRSignal* signalNamed(std::string_view name) const;
};

struct ModuleIR {
    IRSource source;
    TypeArena types;
    BodyArena bodies;
    std::vector<TyId> exprTypes;
    std::vector<ExprUse> exprUses;
    std::vector<TyId> patternTypes;
    // The lowered type of every annotation a body spells, a let's type and a
    // constructor's, by TypeId; unset for every other type node
    std::vector<TyId> annotations;
    // The lowered bodies every pledge, clause, remedy, amends vows function,
    // and course reads its operations from
    LoweredArena lowered;
    TyId unknownType;
    std::vector<IRRecord> records;
    std::vector<IRSum> sums;
    std::vector<IRContract> contracts;
    std::unordered_map<std::string, IRGlobal> globals;
    std::unordered_map<std::string, std::int32_t> recordsByName;

    ModuleIR() = default;
    ModuleIR(ModuleIR&&) = default;
    ModuleIR& operator=(ModuleIR&&) = default;
    ModuleIR(const ModuleIR&) = delete;
    ModuleIR& operator=(const ModuleIR&) = delete;

    // The entry a global name resolves to, null when nothing declares it
    const IRGlobal* global(std::string_view name) const;

    // A record or a schema row by name, null when none has it
    const IRRecord* record(std::string_view name) const;

    // The lowered type of an annotation, the unknown type when the builder
    // lowered none
    TyId annotation(TypeId type) const;
};

/**
 * Renders a fault whose span indexes the program buffer against the file it
 * came from, the same block the front end prints for its own faults.
 * @params source - the source map, diagnostic - the fault to render
 * @returns {std::string} - the rendered block, no trailing newline
 */
std::string renderIRDiagnostic(const IRSource& source, const Diagnostic& diagnostic);

}  // namespace geas
