// The diagnostics of the open documents, each checked through the front
// end geas check runs with every open buffer standing in for its file, see
// lspserver.hpp
#include <set>

#include "check.hpp"
#include "lspserver.hpp"
#include "source.hpp"

namespace geas::lsp {

namespace {

constexpr int severityError = 1;

// What one pass needs: the open buffers by path, and the text of every file
// a fault lands in, read once a pass
class Pass {
public:
    Pass(const Documents& documents, Encoding encoding);

    void checkDocument(const Document& document);

    std::map<std::string, json::Value> take() && { return std::move(published_); }

private:
    void place(const Document& document, const FileFault& fault);
    const std::string& textOf(const std::string& path);
    json::Value diagnosticOf(const FileFault& fault, const std::string& path);

    Encoding encoding_;
    SourceOverlay overlay_;
    std::map<std::string, std::string> openURIs_;
    std::map<std::string, std::string> diskTexts_;
    std::map<std::string, json::Value> published_;
    std::set<std::string> seen_;
};

Pass::Pass(const Documents& documents, Encoding encoding) : encoding_{encoding} {
    for (const auto& [uri, document] : documents) {
        if (!document.path) {
            continue;
        }
        overlay_.emplace(*document.path, document.text);
        openURIs_.emplace(*document.path, uri);
        published_.emplace(uri, json::makeArray());
    }
}

// The text a fault's position is counted in, the open buffer or the disk
const std::string& Pass::textOf(const std::string& path) {
    const auto open = overlay_.find(path);
    if (open != overlay_.end()) {
        return open->second;
    }
    const auto read = diskTexts_.find(path);
    if (read != diskTexts_.end()) {
        return read->second;
    }
    const auto source = loadSource(path);
    return diskTexts_.emplace(path, source ? source->text : std::string{}).first->second;
}

json::Value Pass::diagnosticOf(const FileFault& fault, const std::string& path) {
    const std::string& text = textOf(path);
    const Diagnostic& span = fault.span;
    const std::int64_t lo = fault.isLocated ? span.lo : 0;
    const std::int64_t hi = fault.isLocated ? span.hi : 0;
    return json::makeObject({
        {"range", rangeJSON(text, lo, hi, encoding_)},
        {"severity", json::makeNumber(severityError)},
        {"source", json::makeString("geas")},
        {"message", json::makeString(fault.isLocated ? span.message : fault.rendered)},
    });
}

// Lays one fault under the URI of its file. A fault in another open
// document is that document's own check's to report, and one a second
// document's check reaches again is laid once
void Pass::place(const Document& document, const FileFault& fault) {
    const std::string path = fault.path.empty() ? *document.path : absolutePath(fault.path);
    const auto open = openURIs_.find(path);
    const bool isOwn = path == *document.path;
    if (open != openURIs_.end() && !isOwn) {
        return;
    }
    const std::string uri = isOwn ? document.uri : uriOfPath(path);
    json::Value diagnostic = diagnosticOf(fault, path);
    if (!isOwn && !seen_.insert(uri + '\n' + json::write(diagnostic)).second) {
        return;
    }
    json::Value& list = published_.try_emplace(uri, json::makeArray()).first->second;
    list.items.push_back(std::move(diagnostic));
}

void Pass::checkDocument(const Document& document) {
    auto checked = checkProgramFaults(*document.path, &overlay_);
    if (checked) {
        return;
    }
    for (const FileFault& fault : checked.error()) {
        place(document, fault);
    }
}

}  // namespace

std::map<std::string, json::Value> diagnose(const Documents& documents, Encoding encoding) {
    Pass pass{documents, encoding};
    for (const auto& [uri, document] : documents) {
        if (document.path) {
            pass.checkDocument(document);
        }
    }
    return std::move(pass).take();
}

}  // namespace geas::lsp
