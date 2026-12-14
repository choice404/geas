// The active parameter and the SignatureHelp reply, see lspsignature.hpp
#include "lspsignature.hpp"

namespace geas::lsp {

namespace {

bool opens(TokenKind kind) {
    return kind == TokenKind::LParen || kind == TokenKind::LBracket || kind == TokenKind::LBrace;
}

bool closes(TokenKind kind) {
    return kind == TokenKind::RParen || kind == TokenKind::RBracket || kind == TokenKind::RBrace;
}

// The field a parameter line names, the text before its colon
std::string_view fieldName(std::string_view param) {
    return param.substr(0, param.find(':'));
}

std::int64_t unitsTo(std::string_view label, std::size_t offset, Encoding encoding) {
    return positionAt(label, static_cast<std::int64_t>(offset), encoding).character;
}

}  // namespace

int signatureActive(const Scan& scan, const CallSite& site, const Signature& signature) {
    if (!site.isLiteral) {
        return site.commas;
    }
    int named = -1;
    bool isPastComma = false;
    int depth = 0;
    for (int i = site.open + 1; i <= scan.before; ++i) {
        const TokenKind kind = tokenKind(scan, i);
        depth += opens(kind) ? 1 : closes(kind) ? -1 : 0;
        if (depth != 0) {
            continue;
        }
        if (kind == TokenKind::Ident && tokenKind(scan, i + 1) == TokenKind::Colon) {
            const std::string_view name = tokenText(scan, i);
            named = -1;
            for (std::size_t k = 0; k < signature.params.size(); ++k) {
                named = fieldName(signature.params[k]) == name ? static_cast<int>(k) : named;
            }
            isPastComma = false;
        }
        isPastComma = isPastComma || kind == TokenKind::Comma;
    }
    return named < 0 ? 0 : named + (isPastComma ? 1 : 0);
}

json::Value signatureJSON(const Signature& signature, int active, Encoding encoding) {
    const std::string& label = signature.label;
    const std::size_t open = label.find(signature.opener);
    std::size_t cursor = open == std::string::npos ? label.size() : open + 1;
    std::vector<json::Value> params;
    for (const std::string& param : signature.params) {
        const std::size_t at = label.find(param, cursor);
        if (at == std::string::npos) {
            params.push_back(json::makeObject({{"label", json::makeString(param)}}));
            continue;
        }
        cursor = at + param.size();
        params.push_back(json::makeObject({{"label", json::makeArray({
            json::makeNumber(static_cast<double>(unitsTo(label, at, encoding))),
            json::makeNumber(static_cast<double>(unitsTo(label, cursor, encoding))),
        })}}));
    }
    json::Value info = json::makeObject({{"label", json::makeString(label)}});
    if (!signature.doc.empty()) {
        info.set("documentation", json::makeObject({{"kind", json::makeString("markdown")},
                                                    {"value", json::makeString(signature.doc)}}));
    }
    info.set("parameters", json::makeArray(std::move(params)));
    return json::makeObject({
        {"signatures", json::makeArray({std::move(info)})},
        {"activeSignature", json::makeNumber(0)},
        {"activeParameter", json::makeNumber(active)},
    });
}

}  // namespace geas::lsp
