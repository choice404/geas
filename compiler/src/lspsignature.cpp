// textDocument/signatureHelp, see lspserver.hpp. The buffer is scanned up
// to the cursor the way completion scans it, and the innermost call the
// cursor sits in names the callee: the token right before the call's paren,
// a generic constructor's type, or a record literal's name. Its active
// parameter is the count of commas met right inside the paren, so a comma
// inside a nested bracket, a type argument list, or a string never counts.
// The callee is read through the name index of the buffer as it stands and
// of its last clean text, then by its name, then as a builtin word, so a
// buffer that does not parse still gets an answer
#include "lspserver.hpp"
#include "lspsignature.hpp"

namespace geas::lsp {

namespace {

bool opensDeclaration(TokenKind kind) {
    return kind == TokenKind::KwPledge || kind == TokenKind::KwClause ||
           kind == TokenKind::KwSignal || kind == TokenKind::KwFor ||
           kind == TokenKind::KwEither || kind == TokenKind::KwOr;
}

// The call a paren frame opens, nothing for a grouping paren
std::optional<CallSite> parenCall(const Scan& scan, const Frame& frame) {
    const int callee = frame.open - 1;
    const TokenKind kind = tokenKind(scan, callee);
    const bool isMember = tokenKind(scan, callee - 1) == TokenKind::Dot;
    const bool isName = kind == TokenKind::Ident || (isKeyword(kind) && isMember);
    if (kind != TokenKind::Gt && !isName) {
        return std::nullopt;
    }
    return CallSite{callee, frame.open, false, {}, frame.commas};
}

}  // namespace

std::optional<CallSite> callAt(const Scan& scan) {
    for (std::size_t k = scan.frames.size(); k-- > 1;) {
        const Frame& frame = scan.frames[k];
        if (frame.kind == FrameKind::Bracket || frame.kind == FrameKind::Angle) {
            continue;
        }
        if (frame.kind == FrameKind::Literal) {
            return CallSite{-1, frame.open, true, frame.name, 0};
        }
        if (frame.kind != FrameKind::Paren) {
            return std::nullopt;
        }
        // A declaration's parameter list is no call
        if (opensDeclaration(tokenKind(scan, frame.open - 2))) {
            return std::nullopt;
        }
        if (auto site = parenCall(scan, frame)) {
            return site;
        }
    }
    return std::nullopt;
}

std::vector<std::string> splitParams(std::string_view inner) {
    std::vector<std::string> out;
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= inner.size(); ++i) {
        const char c = i < inner.size() ? inner[i] : ',';
        depth += c == '(' || c == '[' || c == '<' || c == '{' ? 1 : 0;
        depth -= c == ')' || c == ']' || c == '>' || c == '}' ? 1 : 0;
        if (c != ',' || depth > 0) {
            continue;
        }
        std::string_view item = inner.substr(start, i - start);
        while (!item.empty() && item.front() == ' ') {
            item.remove_prefix(1);
        }
        while (!item.empty() && item.back() == ' ') {
            item.remove_suffix(1);
        }
        if (!item.empty()) {
            out.emplace_back(item);
        }
        start = i + 1;
    }
    return out;
}

std::vector<std::string> labelParams(std::string_view label, char opener) {
    const std::size_t open = label.find(opener);
    if (open == std::string_view::npos) {
        return {};
    }
    const char closer = opener == '(' ? ')' : '}';
    int depth = 0;
    for (std::size_t i = open; i < label.size(); ++i) {
        depth += label[i] == opener ? 1 : label[i] == closer ? -1 : 0;
        if (depth == 0) {
            return splitParams(label.substr(open + 1, i - open - 1));
        }
    }
    return splitParams(label.substr(open + 1));
}

Reply Server::signatureHelp(const json::Value& params) {
    const auto text = textOf(params);
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto position = positionOf(params.find("position"));
    if (!position) {
        return std::unexpected(RequestError{errorInvalidParams, "the request names no position"});
    }
    const Scan scan = scanAt(*text, offsetAt(*text, *position, encoding_));
    const auto site = callAt(scan);
    if (!site) {
        return json::makeNull();
    }
    const auto path = pathOfURI(*json::stringAt(params, {"textDocument", "uri"}));
    std::vector<const Analysis*> analyses;
    if (path) {
        analyses.push_back(&analysisOf(absolutePath(*path)));
        const Analysis* good = goodAnalysis(absolutePath(*path));
        if (good != nullptr && good != analyses.front()) {
            analyses.push_back(good);
        }
    }
    const std::string file = path ? absolutePath(*path) : std::string{};
    const auto signature = signatureOf(scan, *site, analyses, file);
    if (!signature) {
        return json::makeNull();
    }
    return signatureJSON(*signature, signatureActive(scan, *site, *signature), encoding_);
}

}  // namespace geas::lsp
