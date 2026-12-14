// The text document side of the server: the open documents, the
// diagnostics published after every change to them, formatting, and the
// document symbols, see lspserver.hpp
#include "fmt.hpp"
#include "lspserver.hpp"
#include "source.hpp"

namespace geas::lsp {

namespace {

std::optional<std::string_view> uriOf(const json::Value& params) {
    return json::stringAt(params, {"textDocument", "uri"});
}

std::unexpected<RequestError> invalidParams(std::string_view message) {
    return std::unexpected(RequestError{errorInvalidParams, std::string{message}});
}

std::optional<std::string> filePathOf(std::string_view uri) {
    const std::optional<std::string> path = pathOfURI(uri);
    if (!path) {
        return std::nullopt;
    }
    return absolutePath(*path);
}

}  // namespace

void Server::didOpen(const json::Value& params) {
    const auto uri = uriOf(params);
    const auto text = json::stringAt(params, {"textDocument", "text"});
    if (!uri || !text) {
        std::fputs("geas lsp: didOpen without a uri and text\n", stderr);
        return;
    }
    const std::int64_t version = json::integerAt(params, {"textDocument", "version"}).value_or(0);
    documents_[std::string{*uri}] =
        Document{std::string{*uri}, filePathOf(*uri), std::string{*text}, version};
    publishAll();
}

void Server::didChange(const json::Value& params) {
    const auto uri = uriOf(params);
    const json::Value* changes = params.find("contentChanges");
    const auto found = uri ? documents_.find(std::string{*uri}) : documents_.end();
    if (found == documents_.end() || changes == nullptr || changes->kind != json::Kind::Array) {
        std::fputs("geas lsp: didChange for no open document or with no changes\n", stderr);
        return;
    }
    if (!applyChanges(found->second.text, *changes, encoding_)) {
        std::fputs("geas lsp: didChange with a change it could not read, the rest dropped\n",
                   stderr);
    }
    found->second.version = json::integerAt(params, {"textDocument", "version"})
                                .value_or(found->second.version + 1);
    publishAll();
}

void Server::didClose(const json::Value& params) {
    const auto uri = uriOf(params);
    const auto found = uri ? documents_.find(std::string{*uri}) : documents_.end();
    if (found != documents_.end() && found->second.path) {
        goodTexts_.erase(*found->second.path);
        goodAnalyses_.erase(*found->second.path);
    }
    if (!uri || documents_.erase(std::string{*uri}) == 0) {
        std::fputs("geas lsp: didClose for no open document\n", stderr);
        return;
    }
    publishAll();
}

// A save rechecks every document, since a saved file may be one another
// open document imports, and takes the saved text when the client sent it
void Server::didSave(const json::Value& params) {
    const auto uri = uriOf(params);
    const auto text = json::stringAt(params, {"text"});
    const auto found = uri ? documents_.find(std::string{*uri}) : documents_.end();
    if (found != documents_.end() && text) {
        found->second.text = std::string{*text};
    }
    publishAll();
}

// Checks every open document and publishes each URI's diagnostics, an
// empty list for a URI that had faults and has none now
void Server::publishAll() {
    // Every analysis and the workspace read the buffers as they were
    analyses_.clear();
    workspace_.reset();
    std::map<std::string, json::Value> fresh = diagnose(documents_, encoding_);
    // A buffer whose check found nothing is the clean text completion reads beside it
    for (const auto& [uri, document] : documents_) {
        const auto found = fresh.find(uri);
        if (document.path && found != fresh.end() && found->second.items.empty()) {
            goodTexts_[*document.path] = document.text;
        }
    }
    for (const std::string& uri : published_) {
        if (!fresh.contains(uri)) {
            fresh.emplace(uri, json::makeArray());
        }
    }
    published_.clear();
    for (auto& [uri, diagnostics] : fresh) {
        json::Value params = json::makeObject({{"uri", json::makeString(uri)}});
        const auto open = documents_.find(uri);
        if (open != documents_.end()) {
            params.set("version", json::makeNumber(static_cast<double>(open->second.version)));
        }
        // An open buffer's list or a file's faults, cleared again when they go
        if (open != documents_.end() || !diagnostics.items.empty()) {
            published_.insert(uri);
        }
        params.set("diagnostics", std::move(diagnostics));
        notify("textDocument/publishDiagnostics", std::move(params));
    }
}

// The text of the document a request names, the open buffer or else the
// file on disk
std::expected<std::string, RequestError> Server::textOf(const json::Value& params) const {
    const auto uri = uriOf(params);
    if (!uri) {
        return invalidParams("the request names no textDocument.uri");
    }
    const auto found = documents_.find(std::string{*uri});
    if (found != documents_.end()) {
        return found->second.text;
    }
    const std::optional<std::string> path = filePathOf(*uri);
    const auto source = path ? loadSource(*path) : std::expected<Source, SourceError>{};
    if (!path || !source) {
        return invalidParams("the document is not open and cannot be read");
    }
    return source->text;
}

Reply Server::formatting(const json::Value& params) {
    const auto text = textOf(params);
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto formatted = formatSource(*text);
    if (!formatted || *formatted == *text) {
        return json::makeArray();
    }
    const auto size = static_cast<std::int64_t>(text->size());
    json::Value edit = json::makeObject({
        {"range", rangeJSON(*text, 0, size, encoding_)},
        {"newText", json::makeString(*formatted)},
    });
    return json::makeArray({std::move(edit)});
}

Reply Server::documentSymbol(const json::Value& params) {
    const auto text = textOf(params);
    if (!text) {
        return std::unexpected(text.error());
    }
    return documentSymbols(*text, encoding_);
}

}  // namespace geas::lsp
