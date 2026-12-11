// The name index, its build and its lookup, see navindex.hpp. The build
// runs in three passes: the declarations, the bodies, and last every name
// token neither claimed, read by what it spells where it sits: a member of
// the contract around it, a global, a declared attribute, or a builtin
// word. That last pass is what lands the names the tree keeps no node for,
// a type in a signature, an after term, a requirements atom, a remedy's
// target, an amends item, or an attribute key
#include <algorithm>

#include "navbuilder.hpp"
#include "vocabularydocs.hpp"

namespace geas::nav {

const Use* Index::at(std::int64_t offset) const {
    const auto after =
        std::ranges::partition_point(uses, [&](const Use& use) { return use.lo <= offset; });
    if (after == uses.begin()) {
        return nullptr;
    }
    const Use& found = *(after - 1);
    return offset <= found.hi ? &found : nullptr;
}

Builder::Builder(const Program& program, Typing typing)
    : program_{program}, ast_{program.ast}, typing_{typing}, view_{program} {}

Index Builder::run() && {
    for (const geas::Decl& decl : ast_.decls) {
        collectTop(decl);
    }
    collectImports();
    for (const geas::Decl& decl : ast_.decls) {
        if (const auto* contract = std::get_if<ContractDecl>(&decl)) {
            walkContract(*contract);
        }
    }
    for (int i = 0; i < view_.count(); ++i) {
        claimFallback(i);
    }
    std::ranges::sort(index_.uses, {}, &Use::lo);
    return std::move(index_);
}

void Builder::addUse(std::int64_t lo, std::int64_t hi, int decl, std::string builtin) {
    index_.uses.push_back(Use{lo, hi, decl, std::move(builtin)});
}

// The first claim on a token holds, a declaration's own name first; a
// claim with neither a declaration nor a builtin keeps the token from the
// last pass and indexes nothing
void Builder::claimToken(int token, int decl, std::string builtin) {
    if (token < 0 || token >= view_.count()) {
        return;
    }
    const Token& at = view_.tokens()[static_cast<std::size_t>(token)];
    if (!claimed_.emplace(at.lo, decl).second) {
        return;
    }
    if (decl >= 0 || !builtin.empty()) {
        addUse(at.lo, at.hi, decl, std::move(builtin));
    }
}

void Builder::claimFallback(int token) {
    const Token& at = view_.tokens()[static_cast<std::size_t>(token)];
    if (at.kind != TokenKind::Ident || claimed_.contains(at.lo)) {
        return;
    }
    const std::string_view name = view_.text(at);
    const int decl = fallbackDecl(name, at.lo);
    const bool isBuiltin = decl < 0 && builtinDoc(name) != nullptr;
    claimToken(token, decl, isBuiltin ? std::string{name} : std::string{});
}

int Builder::fallbackDecl(std::string_view name, std::int64_t offset) const {
    const std::string key{name};
    if (const ContractDecl* contract = contractAround(offset)) {
        const NameTable& members = members_.at(contract);
        if (members.contains(key)) {
            return members.at(key);
        }
    }
    if (globals_.contains(key)) {
        return globals_.at(key);
    }
    return attributes_.contains(key) ? attributes_.at(key) : -1;
}

const ContractDecl* Builder::contractAround(std::int64_t offset) const {
    for (const ContractExtent& extent : extents_) {
        if (offset >= extent.lo && offset < extent.hi && members_.contains(extent.contract)) {
            return extent.contract;
        }
    }
    return nullptr;
}

Index buildIndex(const Program& program, Typing typing) {
    return Builder{program, typing}.run();
}

}  // namespace geas::nav
