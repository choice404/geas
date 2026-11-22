// What every emitter asks of the contract IR: which declared record, sum,
// or contract a type names, which slot a record field or a sum variant
// sits in, the ABI tag and the union field of a type, and the contracts a
// module publishes. One IRLookup rides through an emitter with the fault
// vector code generation errors land in. A construct an emitter does not
// lower is a build error here, never silently wrong output.
//
// The lookup reads the IR and nothing else. Emitters intern the composite
// types they build into the IR's arena as they go, which only ever appends,
// so every id the builder handed out keeps its meaning
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.hpp"
#include "ir.hpp"

namespace geas {

// A record field resolved by name, the slot the ABI stores it in and its type
struct FieldSlot {
    std::int64_t index;
    TyId type;
};

// A variant resolved by name: its declaration index within the owning sum,
// which is the ABI tag a sum value carries, the variant, and the sum
struct VariantSlot {
    std::int64_t index;
    const IRVariant* variant;
    const IRSum* sum;
};

class IRLookup {
public:
    IRLookup(ModuleIR& ir, std::vector<Diagnostic>& diagnostics);

    const ModuleIR& ir() const { return ir_; }
    const BodyArena& bodies() const { return ir_.bodies; }
    TypeArena& types() const { return ir_.types; }

    // Records a build fault over a span
    void fault(std::int64_t lo, std::int64_t hi, std::string message) const;

    // The named build error for a construct outside the lowered subset
    void unsupported(std::int64_t lo, std::int64_t hi, std::string_view what) const;

    bool hasFaults() const { return !diagnostics_.empty(); }

    /**
     * The contracts a module publishes, in declaration order. An internal
     * contract stays inside its package, so no emitter names it.
     * @returns {std::vector<const IRContract*>} - the public contracts
     */
    std::vector<const IRContract*> publicContracts() const;

    // Reports a version attribute that is not an integer literal
    void checkVersionAttr(const IRContract& contract) const;

    // The kind of a checked type, Unknown for an unset id
    TyKind kindOf(TyId type) const;

    // The global kind behind a named type, nullopt for any other type or a
    // name nothing declares
    std::optional<IRGlobalKind> namedKind(TyId type) const;

    // The contract behind an instance type, null when the program declares none
    const IRContract* contractOf(TyId type) const;

    // The sum a named type was declared as, null for anything else
    const IRSum* sumOf(TyId type) const;

    // The declared record or schema row a named type names, null for anything else
    const IRRecord* recordOf(TyId type) const;

    // A field of a record or a schema row by name
    std::optional<FieldSlot> fieldOf(std::string_view record, std::string_view field) const;

    // A variant by name, with its tag in the owning sum
    std::optional<VariantSlot> variantOf(std::string_view name) const;

    /**
     * The GeasTypeTag spelling of a checked type.
     * @params type - the checked type
     * @returns {std::string_view} - the tag, empty for a shape the ABI does not tag one to one
     */
    std::string_view tagOf(TyId type) const;

    /**
     * The GeasValue union field a scalar of this type lives in.
     * @params type - the checked type
     * @returns {std::string_view} - the field, empty for a type that is not one union field
     */
    std::string_view unionFieldOf(TyId type) const;

private:
    ModuleIR& ir_;
    std::vector<Diagnostic>& diagnostics_;
};

}  // namespace geas
