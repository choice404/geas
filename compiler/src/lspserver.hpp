// geas lsp, a language server over standard input and output. It speaks
// JSON-RPC 2.0 in Content-Length frames, keeps every document the client
// opens in memory, checks each one through the same front end geas check
// runs with the open buffers standing in for their files on disk, and
// publishes the faults as diagnostics. It formats a document through geas
// fmt and lists its declarations as document symbols. Requests are
// answered one at a time in the order they come, so a reply never races
// the diagnostics a change before it published
#pragma once

#include <cstdint>
#include <cstdio>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "json.hpp"
#include "lsptext.hpp"

namespace geas::lsp {

// The JSON-RPC and LSP error codes the server answers with
inline constexpr int errorParse = -32700;
inline constexpr int errorInvalidRequest = -32600;
inline constexpr int errorMethodNotFound = -32601;
inline constexpr int errorInvalidParams = -32602;
inline constexpr int errorNotInitialized = -32002;

inline constexpr std::string_view serverVersion = "1.12.0";

// One open document, its local path when its URI is a file one
struct Document {
    std::string uri;
    std::optional<std::string> path;
    std::string text;
    std::int64_t version;
};

// An open document per URI, ordered so every pass walks them the same way
using Documents = std::map<std::string, Document>;

// A request's failure, the code and message its error reply carries
struct RequestError {
    int code;
    std::string message;
};

using Reply = std::expected<json::Value, RequestError>;

class Server {
public:
    Server(std::FILE* in, std::FILE* out) : in_{in}, out_{out} {}

    /**
     * Serves until exit or the end of input.
     * @returns {int} - the exit code, 0 when shutdown came before the end
     */
    int run();

private:
    bool step();
    void frameFault(std::string_view message);
    void dispatch(const json::Value& message);
    void request(std::string_view method, const json::Value& id, const json::Value& params);
    Reply answer(std::string_view method, const json::Value& params);
    void notification(std::string_view method, const json::Value& params);
    json::Value initialize(const json::Value& params);
    void send(const json::Value& message);
    void replyError(const json::Value& id, int code, std::string_view message);
    void notify(std::string_view method, json::Value params);

    void didOpen(const json::Value& params);
    void didChange(const json::Value& params);
    void didClose(const json::Value& params);
    void didSave(const json::Value& params);
    void publishAll();
    Reply formatting(const json::Value& params);
    Reply documentSymbol(const json::Value& params);
    std::expected<std::string, RequestError> textOf(const json::Value& params) const;

    std::FILE* in_;
    std::FILE* out_;
    bool isInitialized_ = false;
    bool isShutdown_ = false;
    bool isExited_ = false;
    Encoding encoding_ = Encoding::UTF16;
    Documents documents_;
    std::set<std::string> published_;
};

/**
 * The diagnostics of every open document's check, per URI. Every open
 * document with a file path has an entry, empty when it checks; a fault in
 * a file no open document is lands under that file's URI, and a fault in
 * another open document is left to that document's own check.
 * @params documents - the open documents, encoding - the agreed unit
 * @returns {std::map<std::string, json::Value>} - a diagnostics array per URI
 */
std::map<std::string, json::Value> diagnose(const Documents& documents, Encoding encoding);

/**
 * The declarations of a source as a DocumentSymbol tree: the top level
 * declarations and, under a contract, its members, a subcontract's pledges
 * and signals under it.
 * @params text - the source, encoding - the agreed unit
 * @returns {json::Value} - the DocumentSymbol array
 */
json::Value documentSymbols(std::string_view text, Encoding encoding);

}  // namespace geas::lsp
