// Find references, see lspserver.hpp. A declaration is known across
// analyses by its file and the offset of its name in that file, so the
// same record read from two roots is one declaration. The search reads the
// analysis of the document asked about and of every open document, each
// with every file its imports reach, and lists every use landing on the
// declaration once
#include <set>

#include "lspserver.hpp"

namespace geas::lsp {

namespace {

// A declaration as every analysis knows it
struct DeclKey {
    std::string path;
    std::int64_t offset;

    bool operator==(const DeclKey&) const = default;
};

std::optional<DeclKey> keyOf(const Analysis& analysis, int decl) {
    if (decl < 0) {
        return std::nullopt;
    }
    const nav::Decl& found = analysis.index.decls[static_cast<std::size_t>(decl)];
    const LoadedFile* file = fileAt(analysis.partial.checked.program, found.lo);
    if (file == nullptr) {
        return std::nullopt;
    }
    return DeclKey{absolutePath(file->path), found.lo - file->base};
}

// Whether a use lands on the declaration a key names, its own name left out
// when the declaration is not wanted
bool isUseOf(const Analysis& analysis, const nav::Use& use, const DeclKey& key,
             const std::string& name, bool hasDeclaration) {
    if (use.decl < 0) {
        return false;
    }
    const nav::Decl& decl = analysis.index.decls[static_cast<std::size_t>(use.decl)];
    if (decl.name != name || (decl.lo == use.lo && !hasDeclaration)) {
        return false;
    }
    return keyOf(analysis, use.decl) == key;
}

}  // namespace

Reply Server::references(const json::Value& params) {
    const auto name = nameAt(params);
    if (!name) {
        return std::unexpected(name.error());
    }
    json::Value found = json::makeArray();
    const auto key = *name ? keyOf(*(*name)->analysis, (*name)->use->decl) : std::nullopt;
    if (!key) {
        return found;
    }
    const bool hasDeclaration =
        json::valueAt(params, {"context", "includeDeclaration"}) == nullptr ||
        json::valueAt(params, {"context", "includeDeclaration"})->boolean;
    std::vector<std::string> roots{absolutePath((*name)->file->path)};
    for (const auto& [uri, document] : documents_) {
        if (document.path) {
            roots.push_back(*document.path);
        }
    }
    const std::string& target =
        (*name)->analysis->index.decls[static_cast<std::size_t>((*name)->use->decl)].name;
    std::set<std::string> seen;
    for (const std::string& root : roots) {
        const Analysis& analysis = analysisOf(root);
        for (const nav::Use& use : analysis.index.uses) {
            if (isUseOf(analysis, use, *key, target, hasDeclaration)) {
                json::Value location = locationOf(analysis, use.lo, use.hi);
                if (seen.insert(json::write(location)).second) {
                    found.items.push_back(std::move(location));
                }
            }
        }
    }
    return found;
}

}  // namespace geas::lsp
