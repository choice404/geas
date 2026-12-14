// The declarations of the name index: every top level declaration, every
// contract member, and the names inside them, parameters, fields, variants,
// and columns, each found by its token, see navbuilder.hpp
#include "navbuilder.hpp"
#include "overloaded.hpp"

namespace geas::nav {

namespace {

std::string quotedName(std::string_view name) {
    return "`" + std::string{name} + "`";
}

std::string joined(const std::vector<std::string>& items, std::string_view separator) {
    std::string out;
    for (const std::string& item : items) {
        out.append(out.empty() ? "" : separator).append(item);
    }
    return out;
}

}  // namespace

int Builder::addDecl(DeclKind kind, std::string_view name, int token, std::string signature,
                     std::string detail, int anchor) {
    if (token < 0 || name.empty()) {
        return -1;
    }
    const Token& at = view_.tokens()[static_cast<std::size_t>(token)];
    index_.decls.push_back(Decl{kind, std::string{name}, at.lo, at.hi, std::move(signature),
                                std::move(detail), view_.docAbove(anchor), {}, owner_});
    const int id = static_cast<int>(index_.decls.size()) - 1;
    claimToken(token, id);
    return id;
}

// The names of a bracketed list from open, each name: Type in order,
// declared with the detail given and filed under the owner's params
void Builder::collectParams(int owner, int name, std::string_view detail) {
    // Only a remedy's 'for target' stands between a name and its list
    int open = name + 1;
    while (view_.kind(open) == TokenKind::KwFor || view_.kind(open) == TokenKind::Ident) {
        ++open;
    }
    if (owner < 0 || view_.kind(open) != TokenKind::LParen) {
        return;
    }
    const int close = view_.closerOf(open);
    const int saved = owner_;
    owner_ = owner;
    int depth = 0;
    for (int i = open; i < close; ++i) {
        const TokenKind kind = view_.kind(i);
        depth += kind == TokenKind::LParen ? 1 : kind == TokenKind::RParen ? -1 : 0;
        if (depth != 1 || kind != TokenKind::Ident || view_.kind(i + 1) != TokenKind::Colon) {
            continue;
        }
        const int param = addDecl(DeclKind::Param, view_.text(i), i, view_.fieldSignature(i),
                                  std::string{detail}, i);
        index_.decls[static_cast<std::size_t>(owner)].params.push_back(param);
    }
    owner_ = saved;
}

// Files every declaration a fields table holds under the declaration it
// was collected for, the record or schema declared after its fields
void Builder::adoptTable(const std::string& table, int owner) {
    const auto found = fields_.find(table);
    if (owner < 0 || found == fields_.end()) {
        return;
    }
    for (const auto& [name, id] : found->second) {
        if (id >= 0) {
            index_.decls[static_cast<std::size_t>(id)].owner = owner;
        }
    }
}

// The fields of a braced body in order, each filed under table
std::vector<std::string> Builder::collectFields(int name, const std::vector<Field>& fields,
                                                DeclKind kind, const std::string& owner) {
    std::vector<std::string> shown;
    int cursor = name + 1;
    while (cursor < view_.count() && view_.kind(cursor) != TokenKind::LBrace) {
        ++cursor;
    }
    const int close = view_.closerOf(cursor);
    NameTable& table = fields_[owner];
    const std::string detail =
        (kind == DeclKind::Column ? "column of " : "field of ") + quotedName(owner);
    for (const Field& field : fields) {
        int at = cursor + 1;
        while (at < close && !(view_.kind(at) == TokenKind::Ident &&
                               view_.text(at) == field.name &&
                               view_.kind(at + 1) == TokenKind::Colon)) {
            ++at;
        }
        if (at >= close) {
            continue;
        }
        shown.push_back(view_.fieldSignature(at));
        table.emplace(field.name, addDecl(kind, field.name, at, shown.back(), detail, at));
        cursor = at;
    }
    return shown;
}

void Builder::collectRecord(const RecordDecl& record) {
    const int name = view_.findName(record.lo, record.hi, record.name);
    if (name < 0) {
        return;
    }
    const std::vector<std::string> fields =
        collectFields(name, record.fields, DeclKind::Field, record.name);
    const std::string signature = "record " + record.name + " { " + joined(fields, ", ") + " }";
    const int start = view_.firstAtOrAfter(record.lo);
    const int id = addDecl(DeclKind::Record, record.name, name, signature, {}, start);
    globals_.emplace(record.name, id);
    adoptTable(record.name, id);
}

void Builder::collectSum(const SumDecl& sum) {
    const int name = view_.findName(sum.lo, sum.hi, sum.name);
    if (name < 0) {
        return;
    }
    std::vector<std::string> shown;
    std::vector<int> tokens;
    int cursor = name + 1;
    for (const Variant& variant : sum.variants) {
        const std::int64_t from = cursor < view_.count()
                                      ? view_.tokens()[static_cast<std::size_t>(cursor)].lo
                                      : INT64_MAX;
        const int at = view_.findName(from, INT64_MAX, variant.name);
        tokens.push_back(at);
        if (at < 0) {
            shown.push_back(variant.name);
            continue;
        }
        const int end = view_.kind(at + 1) == TokenKind::LParen ? view_.closerOf(at + 1) + 1
                                                                : at + 1;
        shown.push_back(view_.join(at, end));
        cursor = end;
    }
    const std::string signature = sum.name + " is either " + joined(shown, " or ");
    const int owner = addDecl(DeclKind::Sum, sum.name, name, signature, {}, name);
    globals_.emplace(sum.name, owner);
    owner_ = owner;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::string& variant = sum.variants[i].name;
        const int id = addDecl(DeclKind::Variant, variant, tokens[i], shown[i],
                               "variant of " + quotedName(sum.name), tokens[i]);
        globals_.emplace(variant, id);
        collectParams(id, tokens[i], "field of " + quotedName(variant));
    }
    owner_ = -1;
}

void Builder::collectProvisional(const ProvisionalDecl& provisional) {
    const int name = view_.findName(provisional.lo, provisional.hi, provisional.name);
    if (name < 0) {
        return;
    }
    const int start = view_.firstAtOrAfter(provisional.lo);
    const int owner = addDecl(DeclKind::Provisional, provisional.name, name,
                              view_.lineSignature(start, false), {}, start);
    globals_.emplace(provisional.name, owner);
    owner_ = owner;
    int cursor = name + 1;
    for (const ClauseSig& sig : provisional.sigs) {
        while (cursor < view_.count() && view_.kind(cursor) != TokenKind::KwClause) {
            ++cursor;
        }
        const int at = view_.kind(cursor + 1) == TokenKind::Ident ? cursor + 1 : -1;
        const int id = addDecl(DeclKind::ProvisionalClause, sig.name, at,
                               view_.lineSignature(cursor, false),
                               "clause of " + quotedName(provisional.name), cursor);
        collectParams(id, at, "parameter of " + quotedName(sig.name));
        cursor += 1;
    }
    owner_ = -1;
}

void Builder::collectAttribute(const AttributeDecl& attribute) {
    const int name = view_.findName(attribute.lo, attribute.hi, attribute.name);
    const int start = view_.firstAtOrAfter(attribute.lo);
    attributes_.emplace(attribute.name, addDecl(DeclKind::Attribute, attribute.name, name,
                                                view_.lineSignature(start, false), {}, start));
}

void Builder::collectTop(const geas::Decl& decl) {
    std::visit(Overloaded{
                   [&](const RecordDecl& d) { collectRecord(d); },
                   [&](const SumDecl& d) { collectSum(d); },
                   [&](const ProvisionalDecl& d) { collectProvisional(d); },
                   [&](const ContractDecl& d) { collectContract(d); },
                   [&](const AttributeDecl& d) { collectAttribute(d); },
               },
               decl);
}

// Every import path lands on the file it loaded, when it loaded one
void Builder::collectImports() {
    for (const Import& import : ast_.imports) {
        std::string relative;
        for (const char c : import.path) {
            relative.push_back(c == '.' ? '/' : c);
        }
        relative.append(".geas");
        for (const LoadedFile& file : program_.files) {
            const bool isTarget = file.path == relative ||
                                  file.path.ends_with("/" + relative);
            if (!isTarget || import.path.empty()) {
                continue;
            }
            index_.decls.push_back(Decl{DeclKind::File, import.path, file.base, file.base,
                                        "import " + import.path, "`" + relative + "`", {}, {}});
            const int id = static_cast<int>(index_.decls.size()) - 1;
            for (int i = view_.firstAtOrAfter(import.lo); i < view_.count() &&
                 view_.tokens()[static_cast<std::size_t>(i)].lo < import.hi; ++i) {
                claimToken(i, id);
            }
            break;
        }
    }
}

}  // namespace geas::nav
