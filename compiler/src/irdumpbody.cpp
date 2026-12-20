// The body layer of the dump-ir listing: every statement, expression, and
// pattern of a body as one line, children indented under it, each
// expression and pattern with the type the checker settled and each
// expression with its use, see irdumper.hpp
#include <array>

#include "emittext.hpp"
#include "irdumper.hpp"
#include "overloaded.hpp"

namespace geas {

namespace {

constexpr std::array useNames = {
    "",          "local",        "vow",          "variant value",   "prior instance",
    "clause call", "variant call", "course pledge call", "len call", "now call",
    "sign call", "resume call",  "instance pledge call", "instance signal call",
    "instance builtin call", "pledge value call", "store call", "instance vow",
    "instance pledge value", "record field", "prior vow"};

constexpr std::array binaryNames = {"add", "sub", "mul", "div", "mod", "eq", "ne",
                                    "lt",  "le",  "gt",  "ge",  "and", "or"};

std::string quotedText(const std::string& body) {
    return joined("\"", body, "\"");
}

}  // namespace

// The type and the use of one expression, the suffix every expression line ends in
std::string IRDumper::usedText(ExprId id) const {
    const auto index = static_cast<std::size_t>(id.index);
    const TyId type = index < ir_.exprTypes.size() ? ir_.exprTypes[index] : TyId{};
    const ExprUse use = index < ir_.exprUses.size() ? ir_.exprUses[index] : ExprUse::None;
    const std::string_view name = useNames[static_cast<std::size_t>(use)];
    return joined(" : ", typeText(type), name.empty() ? "" : " [", name, name.empty() ? "" : "]");
}

// The head of one expression line, its form and its own leaves
std::string IRDumper::exprHead(const Expr& expr) const {
    return std::visit(
        Overloaded{
            [](const IntLiteral& n) { return joined("int ", decimal(n.value), n.isSize ? " size" : ""); },
            [](const FloatLiteral& n) { return joined("float ", n.spelling); },
            [](const StringLiteral& n) { return joined("string ", quotedText(n.body)); },
            [](const CharLiteral& n) { return joined("char ", decimal(n.scalar)); },
            [](const BoolLiteral& n) { return joined("bool ", n.value ? "true" : "false"); },
            [](const DurationLiteral& n) { return joined("duration ", decimal(n.milliseconds), "ms"); },
            [](const Identifier& n) { return joined("name ", n.name); },
            [](const UnaryExpr& n) { return joined("unary ", n.op == UnaryOp::Neg ? "neg" : "not"); },
            [](const BinaryExpr& n) { return joined("binary ", binaryNames[static_cast<std::size_t>(n.op)]); },
            [](const CallExpr&) { return std::string{"call"}; },
            [](const IndexExpr&) { return std::string{"index"}; },
            [](const MemberExpr& n) { return joined("member .", n.name); },
            [](const QuestionExpr&) { return std::string{"question"}; },
            [](const TupleExpr&) { return std::string{"tuple"}; },
            [](const ListExpr&) { return std::string{"list"}; },
            [](const RecordLiteral& n) { return joined("record ", n.name); },
            [](const MatchExpr&) { return std::string{"match"}; },
            [](const WrapExpr& n) { return joined("wrap ", wrapName(n.kind)); },
            [](const NoneExpr&) { return std::string{"none"}; },
            [this](const MapNewExpr& n) { return joined("map new ", typeText(ir_.annotation(n.type))); },
            [this](const GenericNewExpr& n) { return joined("new ", typeText(ir_.annotation(n.type))); },
            [](const AwaitExpr& n) {
                return joined("await ", n.signal,
                              n.withinMilliseconds ? joined(" within ", decimal(*n.withinMilliseconds), "ms")
                                                   : std::string{});
            },
            [](const SelectExpr&) { return std::string{"select"}; },
        },
        expr.kind);
}

void IRDumper::dumpBlock(int level, BlockId block) {
    for (const StmtId stmt : ir_.bodies.block(block).stmts) {
        dumpStmt(level, stmt);
    }
}

// One statement line and its children; a let names the annotation it
// lowered to
void IRDumper::dumpStmt(int level, StmtId id) {
    std::visit(
        Overloaded{
            [&](const LetStmt& let) {
                const std::string annotation =
                    let.type ? joined(": ", typeText(ir_.annotation(*let.type))) : std::string{};
                line(level, joined("let ", let.isMutable ? "mut " : "", let.name, annotation));
                dumpExpr(level + 1, let.value);
            },
            [&](const AssignStmt& assign) {
                line(level, "assign");
                dumpExpr(level + 1, assign.target);
                dumpExpr(level + 1, assign.value);
            },
            [&](const ReturnStmt& ret) {
                line(level, "return");
                if (ret.value) dumpExpr(level + 1, *ret.value);
            },
            [&](const IfStmt& branch) {
                line(level, "if");
                dumpExpr(level + 1, branch.condition);
                line(level + 1, "then");
                dumpBlock(level + 2, branch.thenBlock);
                if (!branch.elseBlock) return;
                line(level + 1, "else");
                dumpBlock(level + 2, *branch.elseBlock);
            },
            [&](const WhileStmt& loop) {
                line(level, "while");
                dumpExpr(level + 1, loop.condition);
                line(level + 1, "do");
                dumpBlock(level + 2, loop.body);
            },
            [&](const ForStmt& loop) {
                line(level, joined("for ", loop.variable));
                dumpExpr(level + 1, loop.iterable);
                line(level + 1, "do");
                dumpBlock(level + 2, loop.body);
            },
            [&](const BreakStmt&) { line(level, "break"); },
            [&](const ContinueStmt&) { line(level, "continue"); },
            [&](const ExprStmt& statement) {
                line(level, "expr");
                dumpExpr(level + 1, statement.expr);
            },
            [&](const SleepStmt& sleep) {
                line(level, "sleep");
                dumpExpr(level + 1, sleep.duration);
            },
            [&](const TogetherStmt& together) {
                line(level, "together");
                dumpBlock(level + 1, together.body);
            },
            [&](const LaneStmt& lane) {
                const std::string binding =
                    lane.name ? joined("let ", lane.isMutable ? "mut " : "", *lane.name, " = ")
                              : std::string{};
                line(level, joined(binding, "branch"));
                dumpBlock(level + 1, lane.body);
            },
        },
        ir_.bodies.stmt(id));
}

void IRDumper::dumpExpr(int level, ExprId id) {
    const Expr& expr = ir_.bodies.expr(id);
    line(level, joined(exprHead(expr), usedText(id)));
    dumpExprChildren(level + 1, expr);
}

// The children of one expression, in source order
void IRDumper::dumpExprChildren(int level, const Expr& expr) {
    std::visit(
        Overloaded{
            [&](const UnaryExpr& n) { dumpExpr(level, n.operand); },
            [&](const BinaryExpr& n) {
                dumpExpr(level, n.lhs);
                dumpExpr(level, n.rhs);
            },
            [&](const CallExpr& n) {
                dumpExpr(level, n.callee);
                dumpArgs(level, n.args);
            },
            [&](const IndexExpr& n) {
                dumpExpr(level, n.base);
                dumpExpr(level, n.index);
            },
            [&](const MemberExpr& n) { dumpExpr(level, n.base); },
            [&](const QuestionExpr& n) { dumpExpr(level, n.operand); },
            [&](const TupleExpr& n) { for (const ExprId e : n.elements) dumpExpr(level, e); },
            [&](const ListExpr& n) { for (const ExprId e : n.elements) dumpExpr(level, e); },
            [&](const RecordLiteral& n) {
                for (const FieldInit& field : n.fields) {
                    line(level, joined("field ", field.name));
                    dumpExpr(level + 1, field.value);
                }
            },
            [&](const MatchExpr& n) { dumpMatch(level, n); },
            [&](const WrapExpr& n) { dumpExpr(level, n.inner); },
            [&](const GenericNewExpr& n) { dumpArgs(level, n.args); },
            [&](const SelectExpr& n) { dumpSelect(level, n); },
            [](const auto&) {},
        },
        expr.kind);
}

void IRDumper::dumpArgs(int level, const std::vector<Argument>& args) {
    for (const Argument& arg : args) {
        line(level, arg.label ? joined("arg ", *arg.label) : std::string{"arg"});
        dumpExpr(level + 1, arg.value);
    }
}

void IRDumper::dumpMatch(int level, const MatchExpr& match) {
    dumpExpr(level, match.scrutinee);
    for (const MatchArm& arm : match.arms) {
        line(level, "arm");
        dumpPattern(level + 1, arm.pattern);
        dumpArmBody(level + 1, arm.body);
    }
}

void IRDumper::dumpSelect(int level, const SelectExpr& select) {
    for (const SelectArm& arm : select.arms) {
        if (const auto* await = std::get_if<AwaitArm>(&arm)) {
            line(level, joined("await arm ", await->signal));
            if (await->binding) dumpPattern(level + 1, *await->binding);
            dumpArmBody(level + 1, await->body);
            continue;
        }
        const auto& timeout = std::get<TimeoutArm>(arm);
        line(level, joined("timeout arm ", decimal(timeout.milliseconds), "ms"));
        dumpArmBody(level + 1, timeout.body);
    }
}

void IRDumper::dumpArmBody(int level, const ArmBody& body) {
    if (const auto* expr = std::get_if<ExprId>(&body)) {
        dumpExpr(level, *expr);
        return;
    }
    line(level, "block");
    dumpBlock(level + 1, std::get<BlockId>(body));
}

// One pattern line with the type the checker gave it, then its children
void IRDumper::dumpPattern(int level, PatternId id) {
    const auto index = static_cast<std::size_t>(id.index);
    const TyId type = index < ir_.patternTypes.size() ? ir_.patternTypes[index] : TyId{};
    const std::string typed = joined(" : ", typeText(type));
    std::visit(
        Overloaded{
            [&](const WildcardPattern&) { line(level, joined("pattern _", typed)); },
            [&](const LiteralPattern& p) {
                line(level, joined("pattern literal", typed));
                dumpExpr(level + 1, p.literal);
            },
            [&](const BindPattern& p) { line(level, joined("pattern bind ", p.name, typed)); },
            [&](const VariantPattern& p) {
                line(level, joined("pattern variant ", p.name, typed));
                for (const PatternId field : p.fields) dumpPattern(level + 1, field);
            },
            [&](const WrapPattern& p) {
                line(level, joined("pattern ", wrapName(p.kind), typed));
                dumpPattern(level + 1, p.inner);
            },
            [&](const NonePattern&) { line(level, joined("pattern None", typed)); },
        },
        ir_.bodies.pattern(id));
}

}  // namespace geas
