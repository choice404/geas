// textDocument/prepareRename and textDocument/rename, see lspserver.hpp.
// Whatever references finds can be renamed, and the edit replaces the
// declaration's name and every use references lists, in every file, the
// files under the workspace root that load the declaring file included. A
// rename is refused with a message, -32602, when the name is a builtin
// word, an import path, a declaration in the library, or one an older
// version's recorded shape names, and when the new name is no identifier,
// a keyword, a builtin type, or a constructor, or would clash with a
// name in scope, see lsprenamecheck.cpp
#include <algorithm>
#include <cctype>

#include "amendshape.hpp"
#include "lspscan.hpp"
#include "lspserver.hpp"
#include "vocabulary.hpp"

namespace geas::lsp {

namespace {

std::unexpected<RequestError> refused(std::string message) {
    return std::unexpected(RequestError{errorInvalidParams, std::move(message)});
}

std::string quoted(std::string_view name) {
    return "'" + std::string{name} + "'";
}

bool isIdentifier(std::string_view name) {
    if (name.empty() || name == "_" || std::isdigit(static_cast<unsigned char>(name[0])) != 0) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    });
}

// Why a new name cannot be one, nothing when it can
std::optional<std::string> badName(std::string_view name) {
    if (!isIdentifier(name)) {
        return quoted(name) + " is not an identifier";
    }
    if (keywordKind(name)) {
        return quoted(name) + " is a keyword";
    }
    const bool isType = std::ranges::find(builtinComposites, name) != builtinComposites.end() ||
                        std::ranges::any_of(builtinScalars,
                                            [&](const auto& scalar) { return scalar.first == name; });
    const bool isConstructor = name == word::some || name == word::none || name == word::ok ||
                               name == word::err || name == word::storeError;
    if (isType || isConstructor) {
        return quoted(name) + " is a word the language brings with it";
    }
    return std::nullopt;
}

// Why the name under a cursor the index left unresolved cannot be renamed
std::string unresolvedReason(std::string_view text, std::int64_t offset) {
    const Scan scan = scanAt(text, offset);
    for (const Frame& frame : scan.frames) {
        if (frame.kind == FrameKind::Amends) {
            return "a name the older version declares lives in its recorded shape, "
                   "not in this source, so it cannot be renamed here";
        }
    }
    return "no declaration is named here";
}

}  // namespace

std::expected<NameAt, RequestError> Server::renameTarget(const json::Value& params) {
    const auto name = nameAt(params);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (!*name) {
        const auto text = textOf(params);
        const auto position = positionOf(params.find("position"));
        return refused(unresolvedReason(*text, offsetAt(*text, *position, encoding_)));
    }
    const nav::Use& use = *(*name)->use;
    if (use.decl < 0) {
        return refused(quoted(use.builtin) + " is a word the language brings with it");
    }
    const nav::Decl& decl = (*name)->analysis->index.decls[static_cast<std::size_t>(use.decl)];
    if (decl.kind == nav::DeclKind::File) {
        return refused("an import names a file, rename the file itself");
    }
    if (const auto reason = refusal(**name)) {
        return refused(*reason);
    }
    return **name;
}

Reply Server::prepareRename(const json::Value& params) {
    const auto target = renameTarget(params);
    if (!target) {
        return std::unexpected(target.error());
    }
    const Program& program = target->analysis->partial.checked.program;
    const LoadedFile& file = *target->file;
    const std::string_view text = std::string_view{program.text}.substr(
        static_cast<std::size_t>(file.base), static_cast<std::size_t>(file.length));
    const nav::Decl& decl = target->analysis->index.decls[static_cast<std::size_t>(
        target->use->decl)];
    return json::makeObject({
        {"range", rangeJSON(text, target->use->lo - file.base, target->use->hi - file.base,
                            encoding_)},
        {"placeholder", json::makeString(decl.name)},
    });
}

Reply Server::rename(const json::Value& params) {
    const auto newName = json::stringAt(params, {"newName"});
    if (!newName) {
        return refused("the request names no newName");
    }
    const auto target = renameTarget(params);
    if (!target) {
        return std::unexpected(target.error());
    }
    if (const auto reason = badName(*newName)) {
        return refused(*reason);
    }
    const std::vector<Occurrence> found = occurrences(*target, true);
    if (const auto reason = clash(*target, std::string{*newName}, found)) {
        return refused(*reason);
    }
    json::Value changes = json::makeObject();
    for (const Occurrence& occurrence : found) {
        const json::Value* list = changes.find(occurrence.uri);
        json::Value edits = list == nullptr ? json::makeArray() : *list;
        edits.items.push_back(json::makeObject({
            {"range", occurrence.range},
            {"newText", json::makeString(*newName)},
        }));
        changes.set(occurrence.uri, std::move(edits));
    }
    return json::makeObject({{"changes", std::move(changes)}});
}

}  // namespace geas::lsp
