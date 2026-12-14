// Find references, see lspserver.hpp. A declaration is known across
// analyses by its file and the offset of its name in that file, so the
// same record read from two roots is one declaration. The search reads the
// analysis of the document asked about, of every open document, and, when
// the client named a workspace root, of every file under it whose program
// loads the declaring file, each with every file its imports reach, and
// lists every use landing on the declaration once
#include <set>

#include "lspserver.hpp"

namespace geas::lsp {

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

namespace {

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

// The files whose analyses may hold a use: the one asked about, every open
// one, and under a workspace root every file loading the declaring file
std::vector<std::string> Server::referenceRoots(const NameAt& name) {
    std::vector<std::string> roots{absolutePath(name.file->path)};
    for (const auto& [uri, document] : documents_) {
        if (document.path) {
            roots.push_back(*document.path);
        }
    }
    const auto key = keyOf(*name.analysis, name.use->decl);
    if (root_ && key) {
        roots.push_back(key->path);
        for (const std::string& root : workspace().rootsLoading(key->path)) {
            roots.push_back(root);
        }
    }
    std::set<std::string> seen;
    std::erase_if(roots, [&](const std::string& root) { return !seen.insert(root).second; });
    return roots;
}

std::vector<Occurrence> Server::occurrences(const NameAt& name, bool hasDeclaration) {
    std::vector<Occurrence> found;
    const auto key = keyOf(*name.analysis, name.use->decl);
    if (!key) {
        return found;
    }
    const std::string target =
        name.analysis->index.decls[static_cast<std::size_t>(name.use->decl)].name;
    std::set<std::pair<std::string, std::int64_t>> seen;
    for (const std::string& root : referenceRoots(name)) {
        const Analysis& analysis = analysisOf(root);
        const Program& program = analysis.partial.checked.program;
        for (const nav::Use& use : analysis.index.uses) {
            const LoadedFile* file = fileAt(program, use.lo);
            if (file == nullptr || !isUseOf(analysis, use, *key, target, hasDeclaration)) {
                continue;
            }
            const std::string path = absolutePath(file->path);
            if (!seen.emplace(path, use.lo - file->base).second) {
                continue;
            }
            const json::Value location = locationOf(analysis, use.lo, use.hi);
            found.push_back(Occurrence{uriFor(path), path, use.lo - file->base,
                                       use.hi - file->base, *location.find("range")});
        }
    }
    return found;
}

Reply Server::references(const json::Value& params) {
    const auto name = nameAt(params);
    if (!name) {
        return std::unexpected(name.error());
    }
    json::Value found = json::makeArray();
    if (!*name || (*name)->use->decl < 0) {
        return found;
    }
    const bool hasDeclaration =
        json::valueAt(params, {"context", "includeDeclaration"}) == nullptr ||
        json::valueAt(params, {"context", "includeDeclaration"})->boolean;
    for (Occurrence& occurrence : occurrences(**name, hasDeclaration)) {
        found.items.push_back(json::makeObject({
            {"uri", json::makeString(occurrence.uri)},
            {"range", std::move(occurrence.range)},
        }));
    }
    return found;
}

}  // namespace geas::lsp
