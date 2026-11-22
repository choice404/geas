// The lookups the contract IR answers itself, see ir.hpp
#include "ir.hpp"

namespace geas {

namespace {

template <typename Map>
const typename Map::mapped_type* findIn(const Map& map, std::string_view name) {
    const auto found = map.find(std::string{name});
    return found == map.end() ? nullptr : &found->second;
}

}  // namespace

const IRMember* IRContract::member(std::string_view name) const {
    return findIn(members, name);
}

const IRPledge* IRContract::pledgeNamed(std::string_view name) const {
    const std::int32_t* index = findIn(pledgesByName, name);
    return index == nullptr ? nullptr : &pledges[static_cast<std::size_t>(*index)];
}

const IRSignal* IRContract::signalNamed(std::string_view name) const {
    const std::int32_t* index = findIn(signalsByName, name);
    return index == nullptr ? nullptr : &signals[static_cast<std::size_t>(*index)];
}

const IRGlobal* ModuleIR::global(std::string_view name) const {
    return findIn(globals, name);
}

const IRRecord* ModuleIR::record(std::string_view name) const {
    const std::int32_t* index = findIn(recordsByName, name);
    return index == nullptr ? nullptr : &records[static_cast<std::size_t>(*index)];
}

TyId ModuleIR::annotation(TypeId type) const {
    if (type.index < 0 || static_cast<std::size_t>(type.index) >= annotations.size()) {
        return unknownType;
    }
    const TyId lowered = annotations[static_cast<std::size_t>(type.index)];
    return lowered.isSet() ? lowered : unknownType;
}

std::string renderIRDiagnostic(const IRSource& source, const Diagnostic& diagnostic) {
    return renderBufferDiagnostic(source.text, source.files, diagnostic);
}

}  // namespace geas
