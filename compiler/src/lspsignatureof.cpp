// The signature a callee shows, see lspsignature.hpp. A declared callee
// shows the line its hover shows, each parameter as the index declared it;
// a builtin shows its line from vocabularydocs.hpp; Contract.sign shows the
// contract's vows; a pledge value shows its pledge type under its own name;
// a record literal shows the record's fields
#include <algorithm>
#include <array>
#include <span>

#include "lspcomplete.hpp"
#include "lspserver.hpp"
#include "lspsignature.hpp"
#include "vocabularydocs.hpp"

namespace geas::lsp {

namespace {

using nav::DeclKind;

constexpr auto builtinCallees = std::to_array<std::string_view>({
    "len", "bytes", "text", "byte_list", "now", "Some", "Ok", "Err", "mut", "asc", "desc", "limit",
});
constexpr auto instanceMethods = std::to_array<std::string_view>({
    "status", "partial", "park", "break", "resume",
});
constexpr std::string_view pledgeWord = "pledge(";

bool isIn(std::span<const std::string_view> words, std::string_view word) {
    return std::ranges::find(words, word) != words.end();
}

bool isCallable(DeclKind kind) {
    return kind == DeclKind::Pledge || kind == DeclKind::Clause || kind == DeclKind::Signal ||
           kind == DeclKind::Variant || kind == DeclKind::ProvisionalClause;
}

Signature fromDecl(const nav::Index& index, const nav::Decl& decl) {
    Signature out{decl.signature, {}, '(', decl.doc};
    for (const int param : decl.params) {
        out.params.push_back(index.decls[static_cast<std::size_t>(param)].signature);
    }
    if (out.params.empty()) {
        out.params = labelParams(out.label, '(');
    }
    return out;
}

// A local or parameter holding a pledge value, its type under its name
std::optional<Signature> pledgeValue(const nav::Decl& decl) {
    const std::size_t at = decl.signature.find(pledgeWord);
    if (at == std::string::npos) {
        return std::nullopt;
    }
    std::string label = decl.name + decl.signature.substr(at + pledgeWord.size() - 1);
    std::vector<std::string> params = labelParams(label, '(');
    return Signature{std::move(label), std::move(params), '(', decl.doc};
}

std::optional<Signature> builtinSignature(std::string_view name) {
    const BuiltinDoc* doc = builtinDoc(name);
    if (doc == nullptr) {
        return std::nullopt;
    }
    return Signature{std::string{doc->signature}, labelParams(doc->signature, '('), '(',
                     std::string{doc->text}};
}

// Contract.sign over the contract's vows by name
std::optional<Signature> signOf(const nav::Index& index, std::string_view contract) {
    const int id = findDecl(index, contract, {DeclKind::Contract});
    if (id < 0) {
        return builtinSignature("sign");
    }
    Signature out{std::string{contract} + ".sign(", {}, '(', {}};
    for (const int vow : membersOf(index, id, {DeclKind::Vow})) {
        std::string_view line = index.decls[static_cast<std::size_t>(vow)].signature;
        line.remove_prefix(line.starts_with("vow ") ? 4 : 0);
        out.params.emplace_back(line);
        out.label.append(out.params.size() > 1 ? ", " : "").append(line);
    }
    out.label.append(") -> ").append(contract);
    out.doc = std::string{builtinDoc("sign")->text};
    return out;
}

const LoadedFile* fileOf(const Analysis& analysis, const std::string& path) {
    for (const LoadedFile& file : analysis.partial.checked.program.files) {
        if (!path.empty() && absolutePath(file.path) == path) {
            return &file;
        }
    }
    return nullptr;
}

// A callee by its name alone: a member of an instance or a module, or a
// pledge, clause, or variant the contract around the cursor reaches
std::optional<Signature> byName(const Scan& scan, const CallSite& site, const nav::Index& index) {
    const std::string_view name = tokenText(scan, site.callee);
    if (tokenKind(scan, site.callee - 1) == TokenKind::Dot) {
        const std::string_view base = tokenText(scan, site.callee - 2);
        if (name == "sign") {
            return signOf(index, base);
        }
        const int member = findDecl(index, name, {DeclKind::Pledge, DeclKind::Signal});
        return member < 0 ? std::nullopt
                          : std::optional{fromDecl(index, index.decls[static_cast<std::size_t>(member)])};
    }
    const auto key = memberAt(scan);
    const int contract = key ? findDecl(index, key->contract, {DeclKind::Contract}) : -1;
    for (const int id : membersOf(index, contract, {DeclKind::Pledge, DeclKind::Clause})) {
        if (index.decls[static_cast<std::size_t>(id)].name == name) {
            return fromDecl(index, index.decls[static_cast<std::size_t>(id)]);
        }
    }
    const int variant = findDecl(index, name, {DeclKind::Variant});
    return variant < 0 ? std::nullopt
                       : std::optional{fromDecl(index, index.decls[static_cast<std::size_t>(variant)])};
}

// A callee through the use the index records on its token
std::optional<Signature> byUse(const Scan& scan, const CallSite& site, const Analysis& analysis,
                               const std::string& path) {
    const LoadedFile* file = fileOf(analysis, path);
    const nav::Index& index = analysis.index;
    const std::int64_t offset =
        file == nullptr ? -1 : file->base + scan.tokens[static_cast<std::size_t>(site.callee)].lo;
    const nav::Use* use = offset < 0 ? nullptr : index.at(offset);
    if (use == nullptr || use->lo != offset) {
        return std::nullopt;
    }
    if (use->decl >= 0) {
        const nav::Decl& decl = index.decls[static_cast<std::size_t>(use->decl)];
        return isCallable(decl.kind) ? std::optional{fromDecl(index, decl)} : pledgeValue(decl);
    }
    if (use->builtin == "sign") {
        return signOf(index, tokenText(scan, site.callee - 2));
    }
    return builtinSignature(use->builtin);
}

// A builtin callee read off the text alone
std::optional<Signature> byWord(const Scan& scan, const CallSite& site) {
    const std::string_view name = tokenText(scan, site.callee);
    if (tokenKind(scan, site.callee - 1) != TokenKind::Dot) {
        return isIn(builtinCallees, name) ? builtinSignature(name) : std::nullopt;
    }
    const std::string_view base = tokenText(scan, site.callee - 2);
    if (base == "Store" || base == "Process") {
        return builtinSignature(std::string{base} + "." + std::string{name});
    }
    return isIn(instanceMethods, name) ? builtinSignature(name) : std::nullopt;
}

// A generic constructor, List<T>(...) and the like, its type as written
std::optional<Signature> genericOf(const Scan& scan, const CallSite& site) {
    int open = site.callee;
    for (int depth = 0; open >= 0; --open) {
        depth += tokenKind(scan, open) == TokenKind::Gt ? 1 : 0;
        depth -= tokenKind(scan, open) == TokenKind::Lt ? 1 : 0;
        if (depth == 0) {
            break;
        }
    }
    const std::string_view name = tokenText(scan, open - 1);
    const BuiltinDoc* doc = builtinDoc(name);
    if (open <= 0 || doc == nullptr) {
        return std::nullopt;
    }
    const auto& tokens = scan.tokens;
    const std::size_t lo = static_cast<std::size_t>(tokens[static_cast<std::size_t>(open - 1)].lo);
    const std::size_t hi = static_cast<std::size_t>(tokens[static_cast<std::size_t>(site.callee)].hi);
    const std::string type{scan.text.substr(lo, hi - lo)};
    const std::vector<std::string> args =
        splitParams(std::string_view{type}.substr(name.size() + 1, type.size() - name.size() - 2));
    std::string inner = name == "List"     ? "elements"
                        : name == "Option" ? "value"
                        : name == "Result" ? "Ok(value) or Err(error)"
                                           : "";
    for (std::size_t i = 0; name == "Tuple" && i < args.size(); ++i) {
        inner.append(i > 0 ? ", " : "").append(args[i]);
    }
    std::string label = type + "(" + inner + ")";
    std::vector<std::string> params = inner.empty() ? std::vector<std::string>{}
                                                    : name == "Tuple" ? args
                                                                      : std::vector{inner};
    return Signature{std::move(label), std::move(params), '(', std::string{doc->text}};
}

std::optional<Signature> literalOf(const nav::Index& index, std::string_view name) {
    const int id = findDecl(index, name, {DeclKind::Record, DeclKind::Schema});
    if (id < 0) {
        return std::nullopt;
    }
    const nav::Decl& decl = index.decls[static_cast<std::size_t>(id)];
    Signature out{decl.signature, {}, '{', decl.doc};
    for (const int field : membersOf(index, id, {DeclKind::Field, DeclKind::Column})) {
        out.params.push_back(index.decls[static_cast<std::size_t>(field)].signature);
    }
    return out;
}

}  // namespace

std::optional<Signature> signatureOf(const Scan& scan, const CallSite& site,
                                     const std::vector<const Analysis*>& analyses,
                                     const std::string& path) {
    if (!site.isLiteral && tokenKind(scan, site.callee) == TokenKind::Gt) {
        return genericOf(scan, site);
    }
    for (const Analysis* analysis : analyses) {
        auto found = site.isLiteral ? literalOf(analysis->index, site.literal)
                                    : byUse(scan, site, *analysis, path);
        found = found || site.isLiteral ? found : byName(scan, site, analysis->index);
        if (found) {
            return found;
        }
    }
    return site.isLiteral ? std::nullopt : byWord(scan, site);
}

}  // namespace geas::lsp
