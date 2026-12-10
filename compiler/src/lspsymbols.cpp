// The document symbols of a source, see lspserver.hpp. A declaration's
// range runs from its first token to the last token before the next
// declaration, or before the closing brace of the body it sits in, so a
// pledge with no body ends at its last term and a contract at its brace.
// The selection range is the declared name. The tree comes from the parser
// alone, a file that does not check still lists what it declares
#include <algorithm>
#include <variant>

#include "lexer.hpp"
#include "lspserver.hpp"
#include "overloaded.hpp"
#include "parser.hpp"

namespace geas::lsp {

namespace {

// The LSP SymbolKind numbers the declarations map onto
enum SymbolKind {
    kindModule = 2,
    kindNamespace = 3,
    kindClass = 5,
    kindMethod = 6,
    kindProperty = 7,
    kindField = 8,
    kindEnum = 10,
    kindInterface = 11,
    kindFunction = 12,
    kindObject = 19,
    kindStruct = 23,
    kindEvent = 24,
};

// What a declaration shows as: its name, the keyword words beside it, and
// its kind
struct Shown {
    std::string name;
    std::string detail;
    int kind;
};

class Builder {
public:
    Builder(std::string_view text, const std::vector<Token>& tokens, Encoding encoding)
        : text_{text}, tokens_{tokens}, encoding_{encoding} {}

    json::Value top(const Ast& ast);

private:
    json::Value contract(const ContractDecl& decl, std::int64_t boundary);
    json::Value members(const std::vector<Member>& list, std::int64_t boundary);
    json::Value subcontract(const SubcontractDecl& decl, std::int64_t boundary);
    json::Value symbol(const Shown& shown, std::int64_t lo, std::int64_t hi, std::int64_t end,
                       std::optional<json::Value> children);
    const Token* lastBefore(std::int64_t boundary) const;
    std::int64_t endBefore(std::int64_t lo, std::int64_t boundary) const;
    std::int64_t closerOf(std::int64_t lo, std::int64_t boundary) const;

    std::string_view text_;
    const std::vector<Token>& tokens_;
    Encoding encoding_;
};

std::int64_t loOf(const auto& decl) {
    return decl.lo;
}

std::int64_t hiOf(const auto& decl) {
    return decl.hi;
}

Shown shownContract(const ContractDecl& decl) {
    return Shown{decl.name, decl.isInternal ? "internal contract" : "contract", kindClass};
}

Shown shownSubcontract(const SubcontractDecl& decl) {
    std::string word = decl.isTransactional ? "transactional subcontract" : "subcontract";
    return Shown{decl.name.value_or("subcontract"), std::move(word), kindNamespace};
}

Shown shownTop(const Decl& decl) {
    return std::visit(
        Overloaded{
            [](const RecordDecl& d) { return Shown{d.name, "record", kindStruct}; },
            [](const SumDecl& d) { return Shown{d.name, "sum", kindEnum}; },
            [](const ProvisionalDecl& d) { return Shown{d.name, "provisional", kindInterface}; },
            [](const ContractDecl& d) { return shownContract(d); },
            [](const AttributeDecl& d) { return Shown{d.name, "attribute", kindProperty}; },
        },
        decl);
}

Shown shownMember(const Member& member) {
    return std::visit(
        Overloaded{
            [](const IncorporateDecl& d) { return Shown{d.name, "incorporate", kindInterface}; },
            [](const VowDecl& d) { return Shown{d.name, "vow", kindField}; },
            [](const PledgeDecl& d) { return Shown{d.name, "pledge", kindMethod}; },
            [](const ClauseDecl& d) { return Shown{d.name, "clause", kindFunction}; },
            [](const SubcontractDecl& d) { return shownSubcontract(d); },
            [](const SchemaDecl& d) { return Shown{d.name, "schema", kindStruct}; },
            [](const RequirementsDecl&) { return Shown{"requirements", "", kindObject}; },
            [](const RemedyDecl& d) { return Shown{d.name, "remedy for " + d.target, kindMethod}; },
            [](const SignalDecl& d) { return Shown{d.name, "signal", kindEvent}; },
            [](const CourseDecl&) { return Shown{"course", "", kindFunction}; },
            [](const AmendsDecl& d) {
                return Shown{"amends " + std::to_string(d.version), "", kindModule};
            },
        },
        member);
}

Shown shownSubMember(const SubMember& member) {
    return std::visit(
        Overloaded{
            [](const PledgeDecl& d) { return Shown{d.name, "pledge", kindMethod}; },
            [](const SignalDecl& d) { return Shown{d.name, "signal", kindEvent}; },
        },
        member);
}

// The last token that starts before boundary, the end of file left out
const Token* Builder::lastBefore(std::int64_t boundary) const {
    const auto after = std::ranges::partition_point(
        tokens_, [&](const Token& token) { return token.lo < boundary; });
    for (auto it = after; it != tokens_.begin();) {
        --it;
        if (it->kind != TokenKind::Eof) {
            return &*it;
        }
    }
    return nullptr;
}

std::int64_t Builder::endBefore(std::int64_t lo, std::int64_t boundary) const {
    const Token* last = lastBefore(boundary);
    return last == nullptr ? lo : std::max(lo, last->hi);
}

// Where a body's members stop: its closing brace when the last token
// before the boundary is one
std::int64_t Builder::closerOf(std::int64_t lo, std::int64_t boundary) const {
    const Token* last = lastBefore(boundary);
    if (last == nullptr || last->kind != TokenKind::RBrace || last->lo < lo) {
        return boundary;
    }
    return last->lo;
}

// The span of the declared name: the first name token in [lo, hi) that
// spells it, or the whole span when none does
std::pair<std::int64_t, std::int64_t> nameSpan(std::string_view text,
                                               const std::vector<Token>& tokens, std::int64_t lo,
                                               std::int64_t hi, std::string_view name) {
    for (const Token& token : tokens) {
        if (token.lo < lo || token.kind != TokenKind::Ident) {
            continue;
        }
        if (token.lo >= hi) {
            break;
        }
        const auto length = static_cast<std::size_t>(token.hi - token.lo);
        if (text.substr(static_cast<std::size_t>(token.lo), length) == name) {
            return {token.lo, token.hi};
        }
    }
    return {lo, hi};
}

json::Value Builder::symbol(const Shown& shown, std::int64_t lo, std::int64_t hi, std::int64_t end,
                            std::optional<json::Value> children) {
    const auto [nameLo, nameHi] = nameSpan(text_, tokens_, lo, hi, shown.name);
    // A name the parser could not read shows as its keyword
    const std::string_view name = shown.name.empty() ? std::string_view{"declaration"} : shown.name;
    json::Value result = json::makeObject({{"name", json::makeString(name)}});
    if (!shown.detail.empty()) {
        result.set("detail", json::makeString(shown.detail));
    }
    result.set("kind", json::makeNumber(shown.kind));
    result.set("range", rangeJSON(text_, lo, std::max(end, nameHi), encoding_));
    result.set("selectionRange", rangeJSON(text_, nameLo, nameHi, encoding_));
    if (children) {
        result.set("children", std::move(*children));
    }
    return result;
}

json::Value Builder::subcontract(const SubcontractDecl& decl, std::int64_t boundary) {
    const std::int64_t closer = closerOf(decl.lo, boundary);
    json::Value children = json::makeArray();
    for (std::size_t i = 0; i < decl.members.size(); ++i) {
        const SubMember& member = decl.members[i];
        const std::int64_t lo = std::visit([](const auto& d) { return loOf(d); }, member);
        const std::int64_t hi = std::visit([](const auto& d) { return hiOf(d); }, member);
        const std::int64_t next = i + 1 < decl.members.size()
                                      ? std::visit([](const auto& d) { return loOf(d); },
                                                   decl.members[i + 1])
                                      : closer;
        children.items.push_back(symbol(shownSubMember(member), lo, hi, endBefore(lo, next), {}));
    }
    return symbol(shownSubcontract(decl), decl.lo, decl.hi, endBefore(decl.lo, boundary),
                  std::move(children));
}

json::Value Builder::members(const std::vector<Member>& list, std::int64_t closer) {
    json::Value children = json::makeArray();
    for (std::size_t i = 0; i < list.size(); ++i) {
        const Member& member = list[i];
        const std::int64_t lo = std::visit([](const auto& d) { return loOf(d); }, member);
        const std::int64_t next =
            i + 1 < list.size() ? std::visit([](const auto& d) { return loOf(d); }, list[i + 1])
                                : closer;
        if (const auto* sub = std::get_if<SubcontractDecl>(&member)) {
            children.items.push_back(subcontract(*sub, next));
            continue;
        }
        const std::int64_t hi = std::visit([](const auto& d) { return hiOf(d); }, member);
        children.items.push_back(symbol(shownMember(member), lo, hi, endBefore(lo, next), {}));
    }
    return children;
}

json::Value Builder::contract(const ContractDecl& decl, std::int64_t boundary) {
    json::Value children = members(decl.members, closerOf(decl.lo, boundary));
    return symbol(shownContract(decl), decl.lo, decl.hi, endBefore(decl.lo, boundary),
                  std::move(children));
}

json::Value Builder::top(const Ast& ast) {
    json::Value result = json::makeArray();
    const auto textEnd = static_cast<std::int64_t>(text_.size()) + 1;
    for (std::size_t i = 0; i < ast.decls.size(); ++i) {
        const Decl& decl = ast.decls[i];
        const std::int64_t lo = std::visit([](const auto& d) { return loOf(d); }, decl);
        const std::int64_t next =
            i + 1 < ast.decls.size()
                ? std::visit([](const auto& d) { return loOf(d); }, ast.decls[i + 1])
                : textEnd;
        if (const auto* found = std::get_if<ContractDecl>(&decl)) {
            result.items.push_back(contract(*found, next));
            continue;
        }
        const std::int64_t hi = std::visit([](const auto& d) { return hiOf(d); }, decl);
        result.items.push_back(symbol(shownTop(decl), lo, hi, endBefore(lo, next), {}));
    }
    return result;
}

}  // namespace

json::Value documentSymbols(std::string_view text, Encoding encoding) {
    const LexResult lexed = lex(text);
    const ParseResult parsed = parse(text, lexed.tokens);
    return Builder{text, lexed.tokens, encoding}.top(parsed.ast);
}

}  // namespace geas::lsp
