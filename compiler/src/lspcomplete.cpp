// textDocument/completion, see lspserver.hpp. The request scans the buffer
// up to the cursor for the place it sits in and the names in scope, then
// reads the program through the patched texts of lsppatch.hpp, the first
// one the loader takes whole, so the imports and the declarations around
// the cursor are known even while the buffer does not parse. The buffer's
// last clean text, the last one its check found no fault in, is read
// beside it for the members and declarations the cut left out. A cursor in
// a string or a comment gets an empty list, and a request whose program
// cannot be read at all still gets the scope the scan found and the
// keywords of its place
#include "lsppatch.hpp"
#include "lspserver.hpp"

namespace geas::lsp {

namespace {

std::unexpected<RequestError> invalidParams(std::string_view message) {
    return std::unexpected(RequestError{errorInvalidParams, std::string{message}});
}

}  // namespace

// The analysis of a buffer's last clean text, kept while that text stands
const Analysis* Server::goodAnalysis(const std::string& path) {
    const auto good = goodTexts_.find(path);
    if (good == goodTexts_.end()) {
        return nullptr;
    }
    auto& [text, analysis] = goodAnalyses_[path];
    if (analysis == nullptr || text != good->second) {
        text = good->second;
        analysis = analyze(documents_, path, &text);
    }
    return analysis.get();
}

// Reads the program around the cursor: the first scope patch that loads
// whole, else the buffer as it stands
void Server::readScope(CompletionRead& read) {
    if (!read.path || read.scope != nullptr) {
        return;
    }
    read.good = goodAnalysis(*read.path);
    const auto good = goodTexts_.find(*read.path);
    const std::string* clean = good == goodTexts_.end() ? nullptr : &good->second;
    for (const Patch& patch : scopePatches(read.scan, read.spot.isStart, clean)) {
        auto analysis = analyze(documents_, *read.path, &patch.text);
        if (analysis->partial.checked.program.isOk) {
            read.scope = analysis.get();
            read.owned.push_back(std::move(analysis));
            return;
        }
    }
    read.scope = &analysisOf(*read.path);
}

Reply Server::completion(const json::Value& params) {
    const auto text = textOf(params);
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto position = positionOf(params.find("position"));
    if (!position) {
        return invalidParams("the request names no position");
    }
    const std::int64_t cursor = offsetAt(*text, *position, encoding_);
    CompletionRead read;
    read.scan = scanAt(*text, cursor);
    read.spot = spotOf(read.scan);
    const auto path = pathOfURI(*json::stringAt(params, {"textDocument", "uri"}));
    read.path = path ? std::optional{absolutePath(*path)} : std::nullopt;
    Items items;
    if (read.spot.place == Place::Import) {
        items = importItems(read.scan, read.path.value_or(""));
    } else if (read.spot.place == Place::Member) {
        items = memberItems(read);
    } else if (read.spot.place != Place::Quiet) {
        readScope(read);
        items = scopeItems(read);
    }
    return completionList(std::move(items), *text, cursor, encoding_);
}

}  // namespace geas::lsp
