// What a rename is held to, see lsprename.cpp. A declaration in the library
// stays as it is, and so does one an older version's recorded shape names
// while an amends block in the program reads that shape, since the block
// would no longer match it. A new name is refused when a declaration of
// the same scope already has it, and then the rename is tried: every file
// it edits is rewritten in memory, every program it touches is read again,
// and each name of each program must land on the same declaration it did
// before, moved by the edit, with no new fault, so a new name that would
// shadow a name in use or be shadowed is refused before any file changes
#include <algorithm>
#include <cstdlib>
#include <set>
#include <tuple>
#include <utility>

#include "amendshape.hpp"
#include "lspserver.hpp"
#include "source.hpp"

namespace geas::lsp {

namespace {

using nav::DeclKind;

// The directories the loader reads the library from
std::vector<std::string> libraryHomes() {
    std::vector<std::string> homes;
    const char* home = std::getenv("GEAS_HOME");
    if (home != nullptr && home[0] != '\0') {
        homes.push_back(absolutePath(home));
    }
    homes.push_back(absolutePath("lib"));
    homes.emplace_back("/usr/local/share/geas");
    homes.emplace_back("/usr/share/geas");
    return homes;
}

// Every name a recorded shape spells, its types and layouts included
std::set<std::string> shapeWords(const RecordedShape& shape) {
    std::string all = shape.contract + " " + shape.shape;
    for (const RecordedVow& vow : shape.vows) {
        all.append(" ").append(vow.name).append(" ").append(vow.type);
    }
    for (const RecordedItem& item : shape.items) {
        all.append(" ").append(item.name).append(" ").append(item.signature);
    }
    for (const TypeLayout& layout : shape.layouts) {
        all.append(" ").append(layout.name).append(" ").append(layout.definition);
    }
    for (const std::string& sub : shape.subs) {
        all.append(" ").append(sub);
    }
    std::set<std::string> words;
    std::string word;
    for (const char c : all + " ") {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
            word.push_back(c);
        } else if (!word.empty()) {
            words.insert(std::exchange(word, {}));
        }
    }
    return words;
}

// The recorded shape an amends block reads that spells a name, as a message
std::optional<std::string> recordedIn(const Analysis& analysis, const std::string& name) {
    const Program& program = analysis.partial.checked.program;
    for (const geas::Decl& top : program.ast.decls) {
        const auto* contract = std::get_if<ContractDecl>(&top);
        const LoadedFile* file = contract == nullptr ? nullptr : fileAt(program, contract->lo);
        for (const Member& member : file == nullptr ? std::vector<Member>{} : contract->members) {
            const auto* amends = std::get_if<AmendsDecl>(&member);
            const auto shape =
                amends == nullptr
                    ? std::expected<RecordedShape, std::string>{std::unexpected(std::string{})}
                    : readRecordedShape(recordedShapePath(directoryOfPath(file->path),
                                                          contract->name, amends->version));
            if (shape && shapeWords(*shape).contains(name)) {
                return "'" + name + "' is recorded in the shape of version " +
                       std::to_string(amends->version) + " of '" + contract->name +
                       "', which its amends block reads, so a rename would leave that block behind";
            }
        }
    }
    return std::nullopt;
}

bool isGlobalKind(const nav::Decl& decl) {
    const bool isTop = decl.owner < 0 && decl.kind != DeclKind::Local &&
                       decl.kind != DeclKind::Param && decl.kind != DeclKind::File;
    return isTop || decl.kind == DeclKind::Variant || decl.kind == DeclKind::Schema;
}

// The contract a member sits in, through its subcontract
int contractOf(const nav::Index& index, int decl) {
    for (int at = decl; at >= 0; at = index.decls[static_cast<std::size_t>(at)].owner) {
        if (index.decls[static_cast<std::size_t>(at)].kind == DeclKind::Contract) {
            return at;
        }
    }
    return -1;
}

// Whether a declaration of the same scope already holds the new name
bool hasSibling(const nav::Index& index, int target, const std::string& newName) {
    const nav::Decl& decl = index.decls[static_cast<std::size_t>(target)];
    const DeclKind ownerKind = decl.owner < 0
                                   ? DeclKind::Local
                                   : index.decls[static_cast<std::size_t>(decl.owner)].kind;
    const bool isMember = ownerKind == DeclKind::Contract || ownerKind == DeclKind::Subcontract;
    const int contract = isMember ? contractOf(index, decl.owner) : -1;
    for (std::size_t i = 0; i < index.decls.size(); ++i) {
        const nav::Decl& other = index.decls[i];
        if (other.name != newName || static_cast<int>(i) == target) {
            continue;
        }
        const bool isSameOwner = other.owner == decl.owner && other.owner >= 0;
        const bool isSameContract = contract >= 0 && contractOf(index, static_cast<int>(i)) ==
                                                         contract && other.kind != DeclKind::Param &&
                                                         other.kind != DeclKind::Local;
        if ((isGlobalKind(decl) && isGlobalKind(other)) || isSameOwner || isSameContract) {
            return true;
        }
    }
    return false;
}

// Where an offset of a file moves to once the edits of that file apply
std::int64_t moved(const std::vector<Occurrence>& edits, const std::string& path,
                   std::int64_t offset, std::int64_t delta) {
    std::int64_t shift = 0;
    for (const Occurrence& edit : edits) {
        shift += edit.path == path && edit.lo < offset ? delta : 0;
    }
    return offset + shift;
}

std::string lineOf(const Analysis& analysis, const LoadedFile& file, std::int64_t lo) {
    const std::string_view text{analysis.partial.checked.program.text};
    const auto line = std::ranges::count(text.substr(static_cast<std::size_t>(file.base),
                                                     static_cast<std::size_t>(lo - file.base)),
                                         '\n');
    return absolutePath(file.path) + ":" + std::to_string(line + 1);
}

// The first name of the old analysis that lands elsewhere in the new one
std::optional<std::string> movedName(const Analysis& before, const Analysis& after,
                                     const std::vector<Occurrence>& edits, std::int64_t delta) {
    const Program& old = before.partial.checked.program;
    for (const nav::Use& use : before.index.uses) {
        const LoadedFile* file = fileAt(old, use.lo);
        const auto key = keyOf(before, use.decl);
        if (file == nullptr || !key) {
            continue;
        }
        const std::string path = absolutePath(file->path);
        const std::int64_t at = moved(edits, path, use.lo - file->base, delta);
        const DeclKey want{key->path, moved(edits, key->path, key->offset, delta)};
        const nav::Use* found = nullptr;
        for (const LoadedFile& now : after.partial.checked.program.files) {
            found = absolutePath(now.path) == path ? after.index.at(now.base + at) : found;
        }
        if (found == nullptr || keyOf(after, found->decl) != std::optional{want}) {
            return lineOf(before, *file, use.lo);
        }
    }
    return std::nullopt;
}

std::size_t faultCount(const std::string& root, const SourceOverlay& overlay) {
    const auto checked = checkProgramFaults(root, &overlay);
    return checked ? 0 : checked.error().size();
}

}  // namespace

std::optional<std::string> Server::refusal(const NameAt& name) {
    const nav::Decl& decl = name.analysis->index.decls[static_cast<std::size_t>(name.use->decl)];
    const auto key = keyOf(*name.analysis, name.use->decl);
    for (const std::string& home : libraryHomes()) {
        if (key && key->path.starts_with(home + "/")) {
            return "'" + decl.name + "' is declared in the library at " + key->path +
                   ", which a rename leaves as it is";
        }
    }
    if (decl.kind == DeclKind::Local || decl.kind == DeclKind::Param) {
        return std::nullopt;
    }
    // Only a program that loads the declaring file can amend over it
    for (const std::string& root : referenceRoots(name)) {
        const Analysis& analysis = analysisOf(root);
        const auto& files = analysis.partial.checked.program.files;
        const bool isLoaded = key && std::ranges::any_of(files, [&](const LoadedFile& file) {
            return absolutePath(file.path) == key->path;
        });
        if (auto recorded = isLoaded ? recordedIn(analysis, decl.name) : std::nullopt) {
            return recorded;
        }
    }
    return std::nullopt;
}

std::optional<std::string> Server::clash(const NameAt& name, const std::string& newName,
                                         const std::vector<Occurrence>& found) {
    const nav::Decl& decl = name.analysis->index.decls[static_cast<std::size_t>(name.use->decl)];
    if (newName == decl.name) {
        return "the declaration is already named '" + newName + "'";
    }
    if (hasSibling(name.analysis->index, name.use->decl, newName)) {
        return "a declaration named '" + newName + "' already sits in the same scope";
    }
    SourceOverlay before;
    for (const auto& [uri, document] : documents_) {
        if (document.path) {
            before.emplace(*document.path, document.text);
        }
    }
    SourceOverlay after = before;
    for (const Occurrence& edit : found) {
        if (!after.contains(edit.path)) {
            const auto source = loadSource(edit.path);
            after.emplace(edit.path, source ? source->text : std::string{});
        }
    }
    const std::int64_t delta = static_cast<std::int64_t>(newName.size()) -
                               static_cast<std::int64_t>(decl.name.size());
    std::vector<const Occurrence*> ordered;
    for (const Occurrence& edit : found) {
        ordered.push_back(&edit);
    }
    // Last first in each file, so every span still reads the text it named
    std::ranges::sort(ordered, [](const Occurrence* a, const Occurrence* b) {
        return std::tie(a->path, b->lo) < std::tie(b->path, a->lo);
    });
    for (const Occurrence* edit : ordered) {
        after[edit->path].replace(static_cast<std::size_t>(edit->lo),
                                  static_cast<std::size_t>(edit->hi - edit->lo), newName);
    }
    for (const std::string& root : referenceRoots(name)) {
        const auto renamed = analyzeOverlay(after, root);
        if (const auto where = movedName(analysisOf(root), *renamed, found, delta)) {
            return "'" + newName + "' would change what the name at " + *where + " reads";
        }
        if (faultCount(root, before) == 0 && faultCount(root, after) > 0) {
            return "'" + newName + "' would leave " + root + ", which checks now, with a fault";
        }
    }
    return std::nullopt;
}

}  // namespace geas::lsp
