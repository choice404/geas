// geas lsp, a language server over standard input and output. It speaks
// JSON-RPC 2.0 in Content-Length frames, keeps every document the client
// opens in memory, checks each one through the same front end geas check
// runs with the open buffers standing in for their files on disk, and
// publishes the faults as diagnostics. It formats a document through geas
// fmt, lists its declarations as document symbols, follows a name to its
// declaration, its hover, and its references through the name index of
// navindex.hpp, offers the words that fit where the cursor sits, shows the
// signature of the call the cursor is inside, and renames
// a declaration everywhere it is used, the files under the workspace root
// that import it included. Requests are
// answered one at a time in the order they come, so a reply never races
// the diagnostics a change before it published
#pragma once

#include <cstdint>
#include <cstdio>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "check.hpp"
#include "json.hpp"
#include "lspcomplete.hpp"
#include "lspscan.hpp"
#include "lsptext.hpp"
#include "lspworkspace.hpp"
#include "navindex.hpp"

namespace geas::lsp {

// The JSON-RPC and LSP error codes the server answers with
inline constexpr int errorParse = -32700;
inline constexpr int errorInvalidRequest = -32600;
inline constexpr int errorMethodNotFound = -32601;
inline constexpr int errorInvalidParams = -32602;
inline constexpr int errorNotInitialized = -32002;

inline constexpr std::string_view serverVersion = "1.16.0";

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

// One root file read as far as the front end gets with the open buffers
// standing in for their files, and the name index built over it
struct Analysis {
    PartialProgram partial;
    nav::Index index;
};

// A name under the cursor: the analysis it was read in, the use there, and
// the file it sits in
struct NameAt {
    const Analysis* analysis;
    const nav::Use* use;
    const LoadedFile* file;
};

// What one completion request reads: the buffer's scan and place, its file,
// the analyses it ran and owns, the one holding the cursor's scope, and the
// analysis of the buffer's last clean text
struct CompletionRead {
    Scan scan;
    Spot spot;
    std::optional<std::string> path;
    std::vector<std::unique_ptr<Analysis>> owned;
    const Analysis* scope = nullptr;
    const Analysis* good = nullptr;
};

// One use of a declaration: the URI it sits in, its file, its span in that
// file, and the range a client reads for it
struct Occurrence {
    std::string uri;
    std::string path;
    std::int64_t lo;
    std::int64_t hi;
    json::Value range;
};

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

    // Navigation, lspnavigate.cpp and lspreferences.cpp
    Reply definition(const json::Value& params);
    Reply hover(const json::Value& params);
    Reply references(const json::Value& params);
    std::expected<std::optional<NameAt>, RequestError> nameAt(const json::Value& params);
    const Analysis& analysisOf(const std::string& path);
    std::string uriFor(const std::string& path) const;
    json::Value locationOf(const Analysis& analysis, std::int64_t lo, std::int64_t hi) const;
    std::vector<Occurrence> occurrences(const NameAt& name, bool hasDeclaration);
    std::vector<std::string> referenceRoots(const NameAt& name);

    // Completion, lspcomplete.cpp, lspcompletescope.cpp, and lspcompletemember.cpp
    Reply completion(const json::Value& params);
    void readScope(CompletionRead& read);
    const Analysis* goodAnalysis(const std::string& path);
    Items scopeItems(CompletionRead& read);
    Items expressionItems(const CompletionRead& read);
    Items memberItems(CompletionRead& read);
    std::optional<Items> typedItems(CompletionRead& read, int base, const Analysis& current);

    // Signature help, lspsignature.cpp
    Reply signatureHelp(const json::Value& params);

    // Rename, lsprename.cpp and lsprenamecheck.cpp
    Reply prepareRename(const json::Value& params);
    Reply rename(const json::Value& params);
    std::expected<NameAt, RequestError> renameTarget(const json::Value& params);
    std::optional<std::string> refusal(const NameAt& name);
    std::optional<std::string> clash(const NameAt& name, const std::string& newName,
                                     const std::vector<Occurrence>& found);

    // The workspace, lspserver.cpp
    void readRoot(const json::Value& params);
    void didChangeWatchedFiles(const json::Value& params);
    Workspace& workspace();

    std::FILE* in_;
    std::FILE* out_;
    bool isInitialized_ = false;
    bool isShutdown_ = false;
    bool isExited_ = false;
    Encoding encoding_ = Encoding::UTF16;
    Documents documents_;
    std::set<std::string> published_;
    std::map<std::string, std::unique_ptr<Analysis>> analyses_;
    std::map<std::string, std::string> goodTexts_;
    std::map<std::string, std::pair<std::string, std::unique_ptr<Analysis>>> goodAnalyses_;
    std::optional<std::string> root_;
    WorkspaceLimits limits_;
    std::unique_ptr<Workspace> workspace_;
    ImportCache importCache_;
};

/**
 * Runs the front end from a root file with every open buffer standing in
 * for its file and builds the name index over what it read.
 * @params documents - the open buffers, path - the root file, text - text standing in for the
 * root, or null to read it from the buffers or the disk
 * @returns {std::unique_ptr<Analysis>} - the analysis
 */
std::unique_ptr<Analysis> analyze(const Documents& documents, const std::string& path,
                                  const std::string* text);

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

/**
 * Applies the content changes of a didChange in order: a change with a
 * range replaces that range, one without replaces the whole text.
 * @params text - the document's text, changes - the contentChanges array, encoding - the agreed unit
 * @returns {bool} - false when a change could not be read, the changes before it applied
 */
bool applyChanges(std::string& text, const json::Value& changes, Encoding encoding);

// A declaration as every analysis knows it, by its file and the offset of
// its name in that file
struct DeclKey {
    std::string path;
    std::int64_t offset;

    bool operator==(const DeclKey&) const = default;
};

/**
 * The key of a declaration of an analysis.
 * @params analysis - the analysis, decl - the declaration's id
 * @returns {std::optional<DeclKey>} - the key, nothing for no declaration or one in no file
 */
std::optional<DeclKey> keyOf(const Analysis& analysis, int decl);

/**
 * Runs the front end from a root file over an overlay and builds the name
 * index over what it read.
 * @params overlay - text standing in for files, root - the root file
 * @returns {std::unique_ptr<Analysis>} - the analysis
 */
std::unique_ptr<Analysis> analyzeOverlay(const SourceOverlay& overlay, const std::string& root);

/**
 * The file of a program a program wide offset falls in.
 * @params program - the loaded program, offset - the offset
 * @returns {const LoadedFile*} - the file, null when the offset is in none
 */
const LoadedFile* fileAt(const Program& program, std::int64_t offset);

}  // namespace geas::lsp
