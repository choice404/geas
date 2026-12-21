// The IR builder's module layer and its driver, see irbuild.hpp
#include "irbuild.hpp"

#include <algorithm>
#include <utility>

#include "irbuilder.hpp"
#include "irlookup.hpp"
#include "lowerbody.hpp"
#include "typetable.hpp"

namespace geas {

IRBuilder::IRBuilder(CheckedProgram& checked) : checked_{checked} {}

// The order matters twice over: the global namespace names contracts by
// their IR index, so the indices come first, and the contracts read the
// tree and the arena, so both move into the IR only once every contract
// is built. The type tables are built last, over the finished IR
ModuleIR IRBuilder::run() && {
    buildSource();
    buildRecords();
    buildSums();
    for (std::size_t i = 0; i < checked_.contracts.size(); ++i) {
        contractIndices_.emplace(checked_.contracts[i].decl, static_cast<std::int32_t>(i));
    }
    buildGlobals();
    buildAnnotations();
    for (ContractShape& shape : checked_.contracts) {
        ir_.contracts.push_back(buildContract(shape));
    }
    ir_.unknownType = checked_.types.unknown();
    ir_.types = std::move(checked_.types);
    ir_.bodies = std::move(static_cast<BodyArena&>(checked_.program.ast));
    ir_.exprTypes = std::move(checked_.tables.exprTypes);
    ir_.exprUses = std::move(checked_.tables.exprUses);
    ir_.patternTypes = std::move(checked_.tables.patternTypes);
    buildTypeTables();
    lowerBodies(ir_);
    return std::move(ir_);
}

void IRBuilder::buildSource() {
    ir_.source.text = std::move(checked_.program.text);
    for (const LoadedFile& file : checked_.program.files) {
        ir_.source.files.push_back(IRSourceFile{file.path, file.base, file.length});
    }
}

// Records and schema rows in declaration order, the first of a name
// winning the way the signature tables keep it
void IRBuilder::buildRecords() {
    const auto add = [&](const std::string& name, std::int64_t lo, std::int64_t hi) {
        const RecordSig* sig = checked_.sigs.record(name);
        if (sig == nullptr || ir_.recordsByName.contains(name)) {
            return;
        }
        ir_.recordsByName.emplace(name, static_cast<std::int32_t>(ir_.records.size()));
        ir_.records.push_back(IRRecord{name, sig->fields, lo, hi});
    };
    for (const Decl& decl : checked_.program.ast.decls) {
        if (const auto* record = std::get_if<RecordDecl>(&decl)) {
            add(record->name, record->lo, record->hi);
        }
        const auto* contract = std::get_if<ContractDecl>(&decl);
        for (std::size_t i = 0; contract != nullptr && i < contract->members.size(); ++i) {
            if (const auto* schema = std::get_if<SchemaDecl>(&contract->members[i])) {
                add(schema->name, schema->lo, schema->hi);
            }
        }
    }
}

// Sums in declaration order, each variant's payload the one its signature
// table entry carries when that entry belongs to this sum
void IRBuilder::buildSums() {
    for (const Decl& decl : checked_.program.ast.decls) {
        const auto* sum = std::get_if<SumDecl>(&decl);
        if (sum == nullptr || sumIndices_.contains(sum->name)) {
            continue;
        }
        IRSum lowered{sum->name, {}, sum->lo, sum->hi};
        for (const Variant& variant : sum->variants) {
            const VariantSig* payload = checked_.sigs.variant(variant.name);
            const bool isOwned = payload != nullptr && payload->owner == sum->name;
            lowered.variants.push_back(
                IRVariant{variant.name, isOwned ? payload->fields : std::vector<FieldSig>{}});
        }
        sumIndices_.emplace(sum->name, static_cast<std::int32_t>(ir_.sums.size()));
        ir_.sums.push_back(std::move(lowered));
    }
}

namespace {

IRGlobalKind globalKindOf(GlobalKind kind) {
    switch (kind) {
        case GlobalKind::Record: return IRGlobalKind::Record;
        case GlobalKind::Sum: return IRGlobalKind::Sum;
        case GlobalKind::Variant: return IRGlobalKind::Variant;
        case GlobalKind::Provisional: return IRGlobalKind::Provisional;
        case GlobalKind::Contract: return IRGlobalKind::Contract;
    }
    return IRGlobalKind::Provisional;
}

template <typename Map>
std::int32_t indexIn(const Map& map, const typename Map::key_type& key) {
    const auto found = map.find(key);
    return found == map.end() ? -1 : found->second;
}

// The tag of a variant within the sum a declaration index names
std::int32_t tagIn(const Ast& ast, int declIndex, const std::string& name) {
    const auto* sum = std::get_if<SumDecl>(&ast.decls[static_cast<std::size_t>(declIndex)]);
    for (std::size_t i = 0; sum != nullptr && i < sum->variants.size(); ++i) {
        if (sum->variants[i].name == name) {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

}  // namespace

void IRBuilder::buildGlobals() {
    const Ast& ast = checked_.program.ast;
    for (const auto& [name, entry] : checked_.resolved.globals) {
        IRGlobal global{globalKindOf(entry.kind), -1, -1, entry.package};
        if (entry.kind == GlobalKind::Record) {
            global.index = indexIn(ir_.recordsByName, name);
        } else if (entry.kind == GlobalKind::Sum) {
            global.index = indexIn(sumIndices_, name);
        } else if (entry.kind == GlobalKind::Variant) {
            const auto* sum =
                std::get_if<SumDecl>(&ast.decls[static_cast<std::size_t>(entry.declIndex)]);
            global.index = sum == nullptr ? -1 : indexIn(sumIndices_, sum->name);
            global.variant = tagIn(ast, entry.declIndex, name);
        } else if (entry.kind == GlobalKind::Contract) {
            global.index = indexIn(contractIndices_, contractAt(ast, entry.declIndex));
        }
        ir_.globals.emplace(name, global);
    }
}

// The package of the contract whose span holds an offset, 0 outside every
// contract, the package a body's annotations lower under
int IRBuilder::packageAt(std::int64_t offset) const {
    for (const ContractShape& shape : checked_.contracts) {
        if (offset < shape.decl->lo || offset >= shape.decl->hi) {
            continue;
        }
        const GlobalEntry* global = checked_.resolved.global(shape.decl->name);
        return global == nullptr ? 0 : global->package;
    }
    return 0;
}

// Lowers every annotation a body spells, a let's type and a constructor's,
// against the span the emitters have always lowered it against. The
// checker already reported whatever these annotations break, so the faults
// lowering raises again are dropped
void IRBuilder::buildAnnotations() {
    const Ast& ast = checked_.program.ast;
    std::vector<Diagnostic> scratch;
    TypeLowering lowering{ast, checked_.resolved, checked_.types, scratch};
    ir_.annotations.assign(ast.types.size(), TyId{});
    const auto lowerAt = [&](TypeId type, std::int64_t lo, std::int64_t hi) {
        if (type.index < 0) {
            return;
        }
        lowering.currentPackage = packageAt(lo);
        ir_.annotations[static_cast<std::size_t>(type.index)] = lowering.lower(type, lo, hi);
    };
    for (const Expr& expr : ast.exprs) {
        if (const auto* map = std::get_if<MapNewExpr>(&expr.kind)) {
            lowerAt(map->type, expr.lo, expr.hi);
        } else if (const auto* ctor = std::get_if<GenericNewExpr>(&expr.kind)) {
            lowerAt(ctor->type, expr.lo, expr.hi);
        }
    }
    for (const Stmt& stmt : ast.stmts) {
        const auto* let = std::get_if<LetStmt>(&stmt);
        if (let != nullptr && let->type) {
            const Expr& value = ast.expr(let->value);
            lowerAt(*let->type, value.lo, value.hi);
        }
    }
}

// The tag of a variant in its sum, -1 when no sum declares it
std::int64_t IRBuilder::variantTag(const std::string& name) const {
    const IRGlobal* global = ir_.global(name);
    if (global == nullptr || global->kind != IRGlobalKind::Variant || global->index < 0) {
        return -1;
    }
    return global->variant;
}

// Each contract's type table, built over the finished IR, the faults it
// meets kept beside it for the emitter that reports them
void IRBuilder::buildTypeTables() {
    for (IRContract& contract : ir_.contracts) {
        std::vector<Diagnostic> faults;
        const IRLookup lookup{ir_, faults};
        contract.types = buildContractTypes(lookup, contract);
        contract.typeFaults = std::move(faults);
    }
}

ModuleIR buildIR(CheckedProgram&& checked) {
    CheckedProgram consumed = std::move(checked);
    return IRBuilder{consumed}.run();
}

}  // namespace geas
