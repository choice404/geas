// Lowering the match expression. The scrutinee lowers once, then each arm
// in source order becomes a test program and a body: an irrefutable arm
// has no test and ends the list, since no later arm can run, and a
// refutable arm's program walks its pattern top down, a tag or literal
// test leaving the arm when it fails, a payload or field read opening the
// next value, a binding copying a value into the local hoisted for it. A
// later arm is held to the type of the first when the position asked for
// nothing
#include "emittext.hpp"
#include "lowerbody.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

constexpr std::int64_t noneTag = 0;
constexpr std::int64_t okTag = 0;
constexpr std::int64_t someOrErrTag = 1;

// The pattern values a test has opened so far, the scrutinee included
std::int32_t openedValues(const LArmTest& test) {
    std::int32_t count = 1;
    for (const LPatternOp& op : test.ops) {
        if (std::holds_alternative<LUnboxRead>(op) || std::holds_alternative<LFieldRead>(op)) {
            ++count;
        }
    }
    return count;
}

}  // namespace

// Whether a bind pattern names a variant of the scrutinee's sum, the one
// case where a bare identifier pattern tests instead of binding
bool BodyLowering::isVariantBind(std::string_view name, TyId scrutinee) const {
    if (lookup_.namedKind(scrutinee) != IRGlobalKind::Sum) {
        return false;
    }
    const std::optional<VariantSlot> variant = lookup_.variantOf(name);
    return variant && variant->sum->name == types().nameOf(scrutinee);
}

bool BodyLowering::isIrrefutable(PatternId id, TyId scrutinee) const {
    const Pattern& pattern = arena().pattern(id);
    if (std::holds_alternative<WildcardPattern>(pattern)) {
        return true;
    }
    const auto* bind = std::get_if<BindPattern>(&pattern);
    return bind != nullptr && !isVariantBind(bind->name, scrutinee);
}

// The payload type a Some, Ok, or Err pattern opens, unknown when the
// scrutinee is not the wrapper the pattern names
TyId BodyLowering::wrapInner(WrapKind kind, TyId type) const {
    const TyNode node = nodeOf(type);
    if (kind == WrapKind::Some) {
        return node.kind == TyKind::Option ? node.args[0] : unknown();
    }
    if (node.kind != TyKind::Result) {
        return unknown();
    }
    return node.args[kind == WrapKind::Err ? 1 : 0];
}

// The bindings a pattern introduces, top down and left to right, the order
// the test assigns them, each a fresh local
void BodyLowering::collectBinds(PatternId id, TyId scrutinee, std::vector<HoistedBind>& binds) {
    const Pattern& pattern = arena().pattern(id);
    if (const auto* bind = std::get_if<BindPattern>(&pattern)) {
        if (!isVariantBind(bind->name, scrutinee)) {
            const LocalId local = out().add(LLocal{bind->name, scrutinee, LLocalKind::Bind});
            binds.push_back(HoistedBind{bind->name, local, scrutinee});
        }
        return;
    }
    if (const auto* wrap = std::get_if<WrapPattern>(&pattern)) {
        collectBinds(wrap->inner, wrapInner(wrap->kind, scrutinee), binds);
        return;
    }
    const auto* variant = std::get_if<VariantPattern>(&pattern);
    if (variant == nullptr) {
        return;
    }
    const std::optional<VariantSlot> slot = lookup_.variantOf(variant->name);
    for (std::size_t i = 0; i < variant->fields.size(); ++i) {
        const bool hasField = slot && i < slot->variant->fields.size();
        collectBinds(variant->fields[i], hasField ? slot->variant->fields[i].type : unknown(),
                     binds);
    }
}

// Appends a read that opens a value and hands back the value's number
std::int32_t BodyLowering::openValue(LArmTest& test, LPatternOp op) {
    const std::int32_t value = openedValues(test);
    test.ops.push_back(std::move(op));
    return value;
}

// A literal pattern: the literal lowers against the scrutinee's type and
// the two compare on their union field, as Strings, or structurally
void BodyLowering::literalTest(const LiteralPattern& pattern, std::int32_t value, TyId type,
                               LArmTest& test) {
    const LExprId lowered = lowerExpr(pattern.literal, type);
    LEqualMode mode = LEqualMode::Scalar;
    if (lookup_.unionFieldOf(type).empty()) {
        mode = kindOf(type) == TyKind::String ? LEqualMode::String : LEqualMode::Deep;
    }
    test.ops.push_back(LLiteralTest{value, mode, type, lowered});
}

// Some(p), Ok(p), Err(p): the tag test, then the payload out of the box
std::size_t BodyLowering::wrapTest(const WrapPattern& wrap, std::int32_t value, TyId type,
                                   const std::vector<HoistedBind>& binds, std::size_t cursor,
                                   LArmTest& test) {
    test.ops.push_back(LTagTest{value, wrap.kind == WrapKind::Ok ? okTag : someOrErrTag});
    const TyId inner = wrapInner(wrap.kind, type);
    const std::int32_t payload = openValue(test, LUnboxRead{value});
    return patternTest(wrap.inner, payload, inner, binds, cursor, test);
}

// A variant pattern: the tag test, then each payload field against its own
// pattern
std::size_t BodyLowering::variantTest(const VariantPattern& pattern, std::int32_t value,
                                      const std::vector<HoistedBind>& binds, std::size_t cursor,
                                      LArmTest& test) {
    const std::optional<VariantSlot> slot = lookup_.variantOf(pattern.name);
    if (!slot) {
        test.ops.push_back(unsupportedFault(
            spanLo_, spanHi_, joined("the pattern '", pattern.name, "' in a pledge body")));
        return cursor;
    }
    test.ops.push_back(LTagTest{value, slot->index});
    for (std::size_t i = 0; i < pattern.fields.size(); ++i) {
        const TyId type =
            i < slot->variant->fields.size() ? slot->variant->fields[i].type : unknown();
        const std::int32_t field =
            openValue(test, LFieldRead{value, static_cast<std::int64_t>(i)});
        cursor = patternTest(pattern.fields[i], field, type, binds, cursor, test);
    }
    return cursor;
}

// The test program of one pattern against a value. cursor walks binds and
// the walk returns where it left it
std::size_t BodyLowering::patternTest(PatternId id, std::int32_t value, TyId type,
                                      const std::vector<HoistedBind>& binds, std::size_t cursor,
                                      LArmTest& test) {
    return std::visit(
        Overloaded{
            [&](const WildcardPattern&) { return cursor; },
            [&](const BindPattern& bind) {
                if (isVariantBind(bind.name, type)) {
                    test.ops.push_back(LTagTest{value, lookup_.variantOf(bind.name)->index});
                    return cursor;
                }
                test.ops.push_back(LBindValue{value, binds[cursor].local});
                return cursor + 1;
            },
            [&](const LiteralPattern& literal) {
                literalTest(literal, value, type, test);
                return cursor;
            },
            [&](const NonePattern&) {
                test.ops.push_back(LTagTest{value, noneTag});
                return cursor;
            },
            [&](const WrapPattern& wrap) {
                return wrapTest(wrap, value, type, binds, cursor, test);
            },
            [&](const VariantPattern& variant) {
                return variantTest(variant, value, binds, cursor, test);
            },
        },
        arena().pattern(id));
}

// The test of a refutable pattern, its bindings collected first
LArmTest BodyLowering::armTest(PatternId pattern, TyId scrutinee,
                               std::vector<HoistedBind>& binds) {
    LArmTest test;
    collectBinds(pattern, scrutinee, binds);
    for (const HoistedBind& bind : binds) {
        test.binds.push_back(bind.local);
    }
    patternTest(pattern, 0, scrutinee, binds, 0, test);
    return test;
}

// A block in value position, a match arm written as a block: the statements
// run in order and a final expression statement's value is the arm's value
TyId BodyLowering::lowerBlockInto(BlockId id, TyId want, LArm& lowered) {
    const std::vector<StmtId>& stmts = arena().block(id).stmts;
    LBlock block;
    pushScope();
    TyId type;
    for (std::size_t i = 0; i < stmts.size(); ++i) {
        const auto* last = std::get_if<ExprStmt>(&arena().stmt(stmts[i]));
        if (i + 1 != stmts.size() || last == nullptr) {
            block.stmts.push_back(lowerStmt(stmts[i]));
            continue;
        }
        lowered.value = lowerExpr(last->expr, want);
        type = typeOf(*lowered.value);
    }
    popScope();
    lowered.block = out().add(std::move(block));
    return type;
}

// One arm body with its bindings in scope. Returns the body's value type,
// unset when a block body ends in anything but an expression
TyId BodyLowering::lowerArmBody(const MatchArm& arm, const std::vector<HoistedBind>& binds,
                                TyId want, LArm& lowered) {
    pushScope();
    for (const HoistedBind& bind : binds) {
        scopes_.back().insert_or_assign(bind.name, bind.local);
    }
    TyId type;
    if (const auto* block = std::get_if<BlockId>(&arm.body)) {
        type = lowerBlockInto(*block, want, lowered);
    } else {
        lowered.block = out().add(LBlock{});
        lowered.value = lowerExpr(std::get<ExprId>(arm.body), want);
        type = typeOf(*lowered.value);
    }
    popScope();
    return type;
}

// The arms from index on. Returns the value type of the first arm lowered,
// the type later arms are held to when the position asked for nothing
TyId BodyLowering::lowerArms(const MatchExpr& match, LExprId scrutinee, std::size_t index,
                             TyId want, std::vector<LArm>& arms) {
    if (index >= match.arms.size()) {
        return TyId{};
    }
    const MatchArm& arm = match.arms[index];
    const TyId type = typeOf(scrutinee);
    std::vector<HoistedBind> binds;
    LArm lowered;
    if (isIrrefutable(arm.pattern, type)) {
        lowered.test.isIrrefutable = true;
        if (const auto* bind = std::get_if<BindPattern>(&arena().pattern(arm.pattern))) {
            const LocalId alias = out().add(LLocal{bind->name, type, LLocalKind::Alias});
            lowered.test.alias = alias;
            binds.push_back(HoistedBind{bind->name, alias, type});
        }
        const TyId first = lowerArmBody(arm, binds, want, lowered);
        arms.push_back(std::move(lowered));
        return first;
    }
    lowered.test = armTest(arm.pattern, type, binds);
    const TyId first = lowerArmBody(arm, binds, want, lowered);
    arms.push_back(std::move(lowered));
    if (index + 1 < match.arms.size()) {
        lowerArms(match, scrutinee, index + 1, want.isSet() ? want : first, arms);
    }
    return first;
}

// The match result starts as Unit, which is also what a statement position
// match leaves behind when its arms end in statements rather than values
LExprId BodyLowering::lowerMatch(const MatchExpr& match, TyId want) {
    const LExprId scrutinee = lowerExpr(match.scrutinee, TyId{});
    std::vector<LArm> arms;
    const TyId first = lowerArms(match, scrutinee, 0, want, arms);
    TyId type = want.isSet() ? want : first;
    if (!type.isSet()) {
        type = unknown();
    }
    return make(type, LMatch{scrutinee, std::move(arms)});
}

}  // namespace geas
