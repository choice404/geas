// The pieces of textDocument/signatureHelp, see lspsignature.cpp for the
// request itself: the call the cursor sits in, read off a scan, and the
// signature its callee shows, read off the name index or the builtin table
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"
#include "lspscan.hpp"
#include "lsptext.hpp"

namespace geas::lsp {

struct Analysis;

// The call around the cursor: the token naming its callee and the token
// opening it, or a record literal's name; and the commas met right inside
struct CallSite {
    int callee = -1;
    int open = -1;
    bool isLiteral = false;
    std::string literal;
    int commas = 0;
};

// One signature a client shows: its label, each parameter as written in
// the label, the opener its parameters follow, and its markdown
struct Signature {
    std::string label;
    std::vector<std::string> params;
    char opener = '(';
    std::string doc;
};

/**
 * The innermost call or record literal a scan's cursor sits in, past every
 * bracket and grouping paren, never past a brace.
 * @params scan - the scan
 * @returns {std::optional<CallSite>} - the call, nothing outside every call or in a declaration's
 * parameter list
 */
std::optional<CallSite> callAt(const Scan& scan);

/**
 * The items of a list split at its outermost commas, trimmed.
 * @params inner - the text between the brackets
 * @returns {std::vector<std::string>} - the items, empty ones dropped
 */
std::vector<std::string> splitParams(std::string_view inner);

/**
 * The parameters of a signature line, the items inside its first bracket.
 * @params label - the line, opener - '(' for a call, '{' for a record
 * @returns {std::vector<std::string>} - the parameters as written
 */
std::vector<std::string> labelParams(std::string_view label, char opener);

/**
 * The signature of a call's callee.
 * @params scan - the scan, site - the call, analyses - the buffer's analyses, the one as it
 * stands first, path - the buffer's absolute file path, empty for none
 * @returns {std::optional<Signature>} - the signature, nothing when the callee is unknown
 */
std::optional<Signature> signatureOf(const Scan& scan, const CallSite& site,
                                     const std::vector<const Analysis*>& analyses,
                                     const std::string& path);

/**
 * The parameter the cursor is on: the commas of a call, or for a record
 * literal the field last named before the cursor, one on past a comma after it.
 * @params scan - the scan, site - the call, signature - its signature
 * @returns {int} - the parameter's index
 */
int signatureActive(const Scan& scan, const CallSite& site, const Signature& signature);

/**
 * The SignatureHelp a client reads, each parameter labeled by its offsets
 * in the label in the agreed unit.
 * @params signature - the signature, active - the active parameter, encoding - the agreed unit
 * @returns {json::Value} - the SignatureHelp
 */
json::Value signatureJSON(const Signature& signature, int active, Encoding encoding);

}  // namespace geas::lsp
