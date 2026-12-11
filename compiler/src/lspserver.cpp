// The server loop, the JSON-RPC dispatch, and the lifecycle, see
// lspserver.hpp
#include "lspserver.hpp"

#include "lsp.hpp"
#include "lsptransport.hpp"

namespace geas::lsp {

namespace {

constexpr int exitSuccess = 0;
constexpr int exitFailure = 1;
constexpr int syncIncremental = 2;

void logLine(std::string_view text) {
    std::fprintf(stderr, "geas lsp: %.*s\n", static_cast<int>(text.size()), text.data());
}

bool isValidId(const json::Value* id) {
    return id != nullptr && (id->kind == json::Kind::Number || id->kind == json::Kind::String);
}

// Whether the client offered UTF-8 positions at initialize
bool offersUTF8(const json::Value& params) {
    const json::Value* offered =
        json::valueAt(params, {"capabilities", "general", "positionEncodings"});
    if (offered == nullptr || offered->kind != json::Kind::Array) {
        return false;
    }
    for (const json::Value& item : offered->items) {
        if (item.kind == json::Kind::String && item.text == "utf-8") {
            return true;
        }
    }
    return false;
}

json::Value capabilities(Encoding encoding) {
    const json::Value sync = json::makeObject({
        {"openClose", json::makeBool(true)},
        {"change", json::makeNumber(syncIncremental)},
        {"save", json::makeObject({{"includeText", json::makeBool(true)}})},
    });
    return json::makeObject({
        {"positionEncoding", json::makeString(encoding == Encoding::UTF8 ? "utf-8" : "utf-16")},
        {"textDocumentSync", sync},
        {"documentFormattingProvider", json::makeBool(true)},
        {"documentSymbolProvider", json::makeBool(true)},
        {"definitionProvider", json::makeBool(true)},
        {"hoverProvider", json::makeBool(true)},
        {"referencesProvider", json::makeBool(true)},
    });
}

}  // namespace

int Server::run() {
    while (!isExited_ && step()) {
    }
    return isShutdown_ ? exitSuccess : exitFailure;
}

// Reads and serves one frame, false once the input can no longer be read
bool Server::step() {
    std::uint64_t oversized = 0;
    const auto body = readMessage(in_, oversized);
    if (body) {
        const auto message = json::parse(*body);
        if (!message) {
            replyError(json::makeNull(), errorParse, message.error());
            return true;
        }
        dispatch(*message);
        return true;
    }
    if (!isRecoverable(body.error())) {
        if (body.error() != FrameError::EndOfInput) {
            logLine(frameErrorMessage(body.error()));
        }
        return false;
    }
    frameFault(frameErrorMessage(body.error()));
    return body.error() != FrameError::TooLarge || skipBody(in_, oversized);
}

void Server::frameFault(std::string_view message) {
    logLine(message);
    replyError(json::makeNull(), errorParse, message);
}

void Server::dispatch(const json::Value& message) {
    const json::Value* id = message.find("id");
    const auto method = json::stringAt(message, {"method"});
    if (message.kind != json::Kind::Object || (id != nullptr && !isValidId(id))) {
        replyError(json::makeNull(), errorInvalidRequest, "not a JSON-RPC message");
        return;
    }
    // A reply to a request the server never sends
    if (!method) {
        if (id == nullptr) {
            replyError(json::makeNull(), errorInvalidRequest, "a message with no method");
        }
        return;
    }
    const json::Value* found = message.find("params");
    const json::Value params = found != nullptr ? *found : json::makeObject();
    if (id == nullptr) {
        notification(*method, params);
        return;
    }
    request(*method, *id, params);
}

void Server::request(std::string_view method, const json::Value& id, const json::Value& params) {
    Reply result = answer(method, params);
    if (!result) {
        replyError(id, result.error().code, result.error().message);
        return;
    }
    send(json::makeObject({
        {"jsonrpc", json::makeString("2.0")},
        {"id", id},
        {"result", std::move(*result)},
    }));
}

Reply Server::answer(std::string_view method, const json::Value& params) {
    if (method == "initialize") {
        if (isInitialized_) {
            return std::unexpected(RequestError{errorInvalidRequest, "already initialized"});
        }
        return initialize(params);
    }
    if (!isInitialized_) {
        return std::unexpected(RequestError{errorNotInitialized, "the server is not initialized"});
    }
    if (isShutdown_) {
        return std::unexpected(RequestError{errorInvalidRequest, "the server is shut down"});
    }
    if (method == "shutdown") {
        isShutdown_ = true;
        return json::makeNull();
    }
    if (method == "textDocument/formatting") {
        return formatting(params);
    }
    if (method == "textDocument/documentSymbol") {
        return documentSymbol(params);
    }
    if (method == "textDocument/definition") {
        return definition(params);
    }
    if (method == "textDocument/hover") {
        return hover(params);
    }
    if (method == "textDocument/references") {
        return references(params);
    }
    return std::unexpected(
        RequestError{errorMethodNotFound, "unknown method " + std::string{method}});
}

void Server::notification(std::string_view method, const json::Value& params) {
    if (method == "exit") {
        isExited_ = true;
        return;
    }
    // Before initialize and after shutdown every other notification drops
    if (!isInitialized_ || isShutdown_) {
        return;
    }
    if (method == "textDocument/didOpen") {
        didOpen(params);
    } else if (method == "textDocument/didChange") {
        didChange(params);
    } else if (method == "textDocument/didClose") {
        didClose(params);
    } else if (method == "textDocument/didSave") {
        didSave(params);
    }
}

json::Value Server::initialize(const json::Value& params) {
    isInitialized_ = true;
    encoding_ = offersUTF8(params) ? Encoding::UTF8 : Encoding::UTF16;
    return json::makeObject({
        {"capabilities", capabilities(encoding_)},
        {"serverInfo", json::makeObject({
                           {"name", json::makeString("geas")},
                           {"version", json::makeString(serverVersion)},
                       })},
    });
}

void Server::send(const json::Value& message) {
    if (!writeMessage(out_, json::write(message))) {
        logLine("could not write a message to standard output");
    }
}

void Server::replyError(const json::Value& id, int code, std::string_view message) {
    const json::Value error = json::makeObject({
        {"code", json::makeNumber(code)},
        {"message", json::makeString(message)},
    });
    send(json::makeObject({{"jsonrpc", json::makeString("2.0")}, {"id", id}, {"error", error}}));
}

void Server::notify(std::string_view method, json::Value params) {
    send(json::makeObject({
        {"jsonrpc", json::makeString("2.0")},
        {"method", json::makeString(method)},
        {"params", std::move(params)},
    }));
}

}  // namespace geas::lsp

namespace geas {

int runLanguageServer() {
    return lsp::Server{stdin, stdout}.run();
}

}  // namespace geas
