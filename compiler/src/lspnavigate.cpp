// Go to definition and hover, and the analyses both read, see
// lspserver.hpp. An analysis is the front end run as far as it gets from
// one root file with every open buffer standing in for its file, and the
// name index built over it. Analyses are kept until the next open, change,
// save, or close, which drops them all, so a request never reads a buffer
// as it was before an edit
#include "lspserver.hpp"
#include "source.hpp"
#include "vocabularydocs.hpp"

namespace geas::lsp {

namespace {

std::unexpected<RequestError> invalidParams(std::string_view message) {
    return std::unexpected(RequestError{errorInvalidParams, std::string{message}});
}

std::string_view textOfFile(const Program& program, const LoadedFile& file) {
    return std::string_view{program.text}.substr(static_cast<std::size_t>(file.base),
                                                 static_cast<std::size_t>(file.length));
}

std::string codeBlock(std::string_view signature) {
    return "```geas\n" + std::string{signature} + "\n```";
}

}  // namespace

const LoadedFile* fileAt(const Program& program, std::int64_t offset) {
    for (const LoadedFile& file : program.files) {
        if (offset >= file.base && offset <= file.base + file.length) {
            return &file;
        }
    }
    return nullptr;
}

std::unique_ptr<Analysis> analyze(const Documents& documents, const std::string& path,
                                  const std::string* text) {
    SourceOverlay overlay;
    for (const auto& [uri, document] : documents) {
        if (document.path) {
            overlay.emplace(*document.path, document.text);
        }
    }
    if (text != nullptr) {
        overlay.insert_or_assign(path, *text);
    }
    return analyzeOverlay(overlay, path);
}

std::unique_ptr<Analysis> analyzeOverlay(const SourceOverlay& overlay, const std::string& root) {
    auto analysis = std::make_unique<Analysis>();
    analysis->partial = checkProgramPartial(root, &overlay);
    const CheckedProgram& checked = analysis->partial.checked;
    const nav::Typing typing = analysis->partial.isTyped
                                   ? nav::Typing{&checked.tables, &checked.types}
                                   : nav::Typing{};
    analysis->index = nav::buildIndex(checked.program, typing);
    return analysis;
}

const Analysis& Server::analysisOf(const std::string& path) {
    const auto cached = analyses_.find(path);
    if (cached != analyses_.end()) {
        return *cached->second;
    }
    return *analyses_.emplace(path, analyze(documents_, path, nullptr)).first->second;
}

// The URI a file goes by: the open buffer's own when one holds it
std::string Server::uriFor(const std::string& path) const {
    const std::string absolute = absolutePath(path);
    for (const auto& [uri, document] : documents_) {
        if (document.path == absolute) {
            return uri;
        }
    }
    return uriOfPath(absolute);
}

json::Value Server::locationOf(const Analysis& analysis, std::int64_t lo, std::int64_t hi) const {
    const Program& program = analysis.partial.checked.program;
    const LoadedFile* file = fileAt(program, lo);
    if (file == nullptr) {
        return json::makeNull();
    }
    return json::makeObject({
        {"uri", json::makeString(uriFor(file->path))},
        {"range", rangeJSON(textOfFile(program, *file), lo - file->base, hi - file->base,
                            encoding_)},
    });
}

// The name under a request's position, nothing when the URI is no file or
// no indexed name sits there
std::expected<std::optional<NameAt>, RequestError> Server::nameAt(const json::Value& params) {
    const auto text = textOf(params);
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto position = positionOf(params.find("position"));
    if (!position) {
        return invalidParams("the request names no position");
    }
    const auto uri = json::stringAt(params, {"textDocument", "uri"});
    const std::optional<std::string> path = pathOfURI(*uri);
    if (!path) {
        return std::nullopt;
    }
    const Analysis& analysis = analysisOf(absolutePath(*path));
    const Program& program = analysis.partial.checked.program;
    for (const LoadedFile& file : program.files) {
        if (absolutePath(file.path) != absolutePath(*path)) {
            continue;
        }
        const std::int64_t offset =
            file.base + offsetAt(textOfFile(program, file), *position, encoding_);
        const nav::Use* use = analysis.index.at(offset);
        return use == nullptr ? std::nullopt : std::optional{NameAt{&analysis, use, &file}};
    }
    return std::nullopt;
}

Reply Server::definition(const json::Value& params) {
    const auto name = nameAt(params);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (!*name || (*name)->use->decl < 0) {
        return json::makeNull();
    }
    const nav::Decl& decl =
        (*name)->analysis->index.decls[static_cast<std::size_t>((*name)->use->decl)];
    return locationOf(*(*name)->analysis, decl.lo, decl.hi);
}

Reply Server::hover(const json::Value& params) {
    const auto name = nameAt(params);
    if (!name) {
        return std::unexpected(name.error());
    }
    if (!*name) {
        return json::makeNull();
    }
    const nav::Use& use = *(*name)->use;
    std::string markdown;
    if (use.decl >= 0) {
        markdown = declMarkdown((*name)->analysis->index.decls[static_cast<std::size_t>(use.decl)]);
    } else if (const BuiltinDoc* doc = builtinDoc(use.builtin)) {
        markdown = codeBlock(doc->signature) + "\n\n" + std::string{doc->text};
    } else {
        return json::makeNull();
    }
    const LoadedFile& file = *(*name)->file;
    const std::string_view text = textOfFile((*name)->analysis->partial.checked.program, file);
    return json::makeObject({
        {"contents", json::makeObject({{"kind", json::makeString("markdown")},
                                       {"value", json::makeString(markdown)}})},
        {"range", rangeJSON(text, use.lo - file.base, use.hi - file.base, encoding_)},
    });
}

}  // namespace geas::lsp
