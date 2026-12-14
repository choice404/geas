// The items after a dot, see lspserver.hpp. A name the text decides alone
// goes first: prior in an amends block reads the older version's vows,
// Store and Process their operations, a contract's name sign and resume, a
// sum's name its variants, and an imported module's last name the
// declarations it makes public, the last two offered as the bare name since
// the language reads them unqualified. Any other base is typed by the
// checker, over the buffer as it stands and then over the patched texts of
// lsppatch.hpp, and what its type holds is offered: a signed instance's
// vows, pledges, and signals with the lifecycle methods, a record's fields,
// a schema row's columns. A base no text types gets the scope, the
// keywords, and every member and field the program declares
#include <cstdlib>

#include "amendshape.hpp"
#include "lsppatch.hpp"
#include "lspserver.hpp"
#include "vocabulary.hpp"
#include "vocabularydocs.hpp"

namespace geas::lsp {

namespace {

using nav::DeclKind;

// What a base was typed as and the analysis that typed it
struct Typed {
    TyNode node;
    const Analysis* analysis;
};

std::int64_t baseOf(const Analysis& analysis, const std::string& path) {
    for (const LoadedFile& file : analysis.partial.checked.program.files) {
        if (absolutePath(file.path) == path) {
            return file.base;
        }
    }
    return -1;
}

// The type the checker gave the expression over a span of the file
std::optional<TyNode> typeAt(const Analysis& analysis, const std::string& path, std::int64_t lo,
                             std::int64_t hi) {
    const std::int64_t base = baseOf(analysis, path);
    const CheckedProgram& checked = analysis.partial.checked;
    if (!analysis.partial.isTyped || base < 0) {
        return std::nullopt;
    }
    const std::vector<Expr>& exprs = checked.program.ast.exprs;
    for (std::size_t i = 0; i < exprs.size() && i < checked.tables.exprTypes.size(); ++i) {
        const TyId type = checked.tables.exprTypes[i];
        if (exprs[i].lo != base + lo || exprs[i].hi != base + hi || !type.isSet()) {
            continue;
        }
        if (checked.types.node(type).kind != TyKind::Unknown) {
            return checked.types.node(type);
        }
    }
    return std::nullopt;
}

// A map read in an assignment's target names the value's slot, so a base
// ending in an index reads the Option's inner type as well
TyNode slotOf(const TyNode& node, const Analysis& analysis, const Scan& scan) {
    const bool isIndexed = tokenKind(scan, scan.before - 1) == TokenKind::RBracket;
    if (node.kind != TyKind::Option || !isIndexed || node.args.empty()) {
        return node;
    }
    return analysis.partial.checked.types.node(node.args[0]);
}

bool isBound(const Scan& scan, std::string_view name) {
    for (const Frame& frame : scan.frames) {
        for (const Binding& bind : frame.binds) {
            if (bind.name == name) {
                return true;
            }
        }
    }
    return false;
}

std::string frameName(const Scan& scan, FrameKind kind) {
    for (auto frame = scan.frames.rbegin(); frame != scan.frames.rend(); ++frame) {
        if (frame->kind == kind) {
            return frame->name;
        }
    }
    return {};
}

std::vector<const Analysis*> sourcesOf(std::initializer_list<const Analysis*> analyses) {
    std::vector<const Analysis*> sources;
    for (const Analysis* analysis : analyses) {
        if (analysis != nullptr) {
            sources.push_back(analysis);
        }
    }
    return sources;
}

Items operationItems(std::string_view library) {
    Items items;
    const std::string prefix = std::string{library} + ".";
    for (const BuiltinDoc& doc : builtinDocs) {
        if (doc.name.starts_with(prefix)) {
            items.push_back(builtinItem(doc.name, doc.name.substr(prefix.size()),
                                        itemkind::method, Rank::Builtin));
        }
    }
    return items;
}

Item qualified(const nav::Decl& decl, const Scan& scan, int base) {
    Item item = declItem(decl, Rank::Member);
    item.replaceLo = scan.tokens[static_cast<std::size_t>(base)].lo;
    item.filter = std::string{tokenText(scan, base)} + "." + decl.name;
    return item;
}

// The declarations a loaded module makes public, offered unqualified
void addModule(Items& items, const Analysis& analysis, const nav::Decl& file, const Scan& scan,
               int base) {
    for (const LoadedFile& loaded : analysis.partial.checked.program.files) {
        if (loaded.base != file.lo) {
            continue;
        }
        for (const nav::Decl& decl : analysis.index.decls) {
            const bool isInside = decl.lo >= loaded.base && decl.lo < loaded.base + loaded.length;
            const bool isTop = decl.owner < 0 || decl.kind == DeclKind::Variant;
            const bool isPublic = !decl.signature.starts_with("internal ");
            const bool isDecl = decl.kind != DeclKind::Local && decl.kind != DeclKind::File;
            if (isInside && isTop && isPublic && isDecl) {
                items.push_back(qualified(decl, scan, base));
            }
        }
    }
}

// The items a lone name before the dot decides, nothing when it is a value
std::optional<Items> namedItems(const CompletionRead& read, int base, const Analysis* current) {
    const Scan& scan = read.scan;
    const std::string_view name = tokenText(scan, base);
    if (base != scan.before - 1 || tokenKind(scan, base) != TokenKind::Ident || isBound(scan, name)) {
        return std::nullopt;
    }
    const std::string amends = frameName(scan, FrameKind::Amends);
    if (name == word::prior && !amends.empty()) {
        return recordedItems(read.path.value_or(""), frameName(scan, FrameKind::Contract), amends,
                             true);
    }
    Items items;
    for (const Analysis* analysis : sourcesOf({current, read.scope, read.good})) {
        const nav::Index& index = analysis->index;
        if (findDecl(index, name, {DeclKind::Contract}) >= 0) {
            items.push_back(builtinItem(word::sign, word::sign, itemkind::method, Rank::Builtin));
            items.push_back(builtinItem(word::resume, word::resume, itemkind::method, Rank::Builtin));
        }
        for (const int variant : membersOf(index, findDecl(index, name, {DeclKind::Sum}),
                                           {DeclKind::Variant})) {
            items.push_back(qualified(index.decls[static_cast<std::size_t>(variant)], scan, base));
        }
        for (const nav::Decl& decl : index.decls) {
            const bool isModule = decl.kind == DeclKind::File &&
                                  (decl.name == name || decl.name.ends_with("." + std::string{name}));
            if (isModule) {
                addModule(items, *analysis, decl, scan, base);
            }
        }
    }
    if (items.empty() && (name == "Store" || name == "Process")) {
        return operationItems(name);
    }
    return items.empty() ? std::nullopt : std::optional{std::move(items)};
}

void addPartialResult(Items& items) {
    const BuiltinDoc* doc = builtinDoc("PartialResult");
    const std::string_view signature = doc->signature;
    const std::size_t open = signature.find('{');
    std::string_view fields = signature.substr(open + 1, signature.rfind('}') - open - 1);
    while (!fields.empty()) {
        const std::size_t comma = std::min(fields.find(','), fields.size());
        std::string field{fields.substr(0, comma)};
        field.erase(0, field.find_first_not_of(' '));
        field.erase(field.find_last_not_of(' ') + 1);
        const std::string label = field.substr(0, field.find(':'));
        items.push_back(Item{label, itemkind::field, field,
                             "```geas\n" + field + "\n```\n\nfield of `PartialResult`",
                             Rank::Member, {}, {}});
        fields.remove_prefix(std::min(comma + 1, fields.size()));
    }
}

Items typeItems(const Typed& typed, const Analysis* good) {
    Items items;
    for (const Analysis* analysis : sourcesOf({typed.analysis, good})) {
        if (typed.node.kind == TyKind::Contract) {
            addMembers(items, analysis->index, typed.node.name, {DeclKind::Contract},
                       {DeclKind::Vow, DeclKind::Pledge, DeclKind::Signal}, Rank::Member);
        } else if (typed.node.kind == TyKind::Named) {
            addMembers(items, analysis->index, typed.node.name,
                       {DeclKind::Record, DeclKind::Schema}, {DeclKind::Field, DeclKind::Column},
                       Rank::Member);
        }
    }
    if (typed.node.kind == TyKind::Contract) {
        for (const std::string_view method : {word::status, word::partial, word::park,
                                              std::string_view{"break"}}) {
            items.push_back(builtinItem(method, method, itemkind::method, Rank::Builtin));
        }
    }
    if (typed.node.kind == TyKind::Named && typed.node.name == "PartialResult") {
        addPartialResult(items);
    }
    return items;
}

}  // namespace

Items recordedItems(const std::string& path, const std::string& contract,
                    const std::string& version, bool isVowsOnly) {
    Items items;
    const auto number = version.empty() ? 0 : std::strtoll(version.c_str(), nullptr, 10);
    const auto shape = readRecordedShape(recordedShapePath(directoryOfPath(path), contract, number));
    if (!shape) {
        return items;
    }
    const std::string where = "in version " + version + " of `" + contract + "`";
    const auto add = [&](const std::string& name, int kind, const std::string& line) {
        items.push_back(Item{name, kind, line, "```geas\n" + line + "\n```\n\n" + where,
                             Rank::Member, {}, {}});
    };
    for (const RecordedVow& vow : shape->vows) {
        add(vow.name, itemkind::property, "vow " + vow.name + ": " + vow.type);
    }
    if (isVowsOnly) {
        return items;
    }
    for (const RecordedItem& item : shape->items) {
        add(item.name, item.isSignal ? itemkind::event : itemkind::method,
            (item.isSignal ? "signal " : "pledge ") + item.name);
    }
    for (const std::string& sub : shape->subs) {
        add(sub, itemkind::module, "subcontract " + sub);
    }
    for (const RecordedRemedy& remedy : shape->remedies) {
        add(remedy.name, itemkind::method, "remedy " + remedy.name + " for " + remedy.target);
    }
    return items;
}

namespace {

// The generic set after a dot nothing typed: every member in reach
void addAnyMember(Items& items, const CompletionRead& read) {
    for (const std::string_view method : {word::status, word::partial, word::park,
                                          std::string_view{"break"}}) {
        items.push_back(builtinItem(method, method, itemkind::method, Rank::Builtin));
    }
    for (const Analysis* analysis : sourcesOf({read.scope, read.good})) {
        for (const nav::Decl& decl : analysis->index.decls) {
            const bool isMember = decl.kind == DeclKind::Field || decl.kind == DeclKind::Column ||
                                  decl.kind == DeclKind::Vow || decl.kind == DeclKind::Pledge ||
                                  decl.kind == DeclKind::Signal;
            if (isMember) {
                items.push_back(declItem(decl, Rank::Member));
            }
        }
    }
}

}  // namespace

// The members of a base the buffer typed, else one a patched copy typed
std::optional<Items> Server::typedItems(CompletionRead& read, int base, const Analysis& current) {
    const std::int64_t lo = read.scan.tokens[static_cast<std::size_t>(base)].lo;
    const std::int64_t hi = read.scan.tokens[static_cast<std::size_t>(read.scan.before - 1)].hi;
    if (const auto node = typeAt(current, *read.path, lo, hi)) {
        return typeItems(Typed{slotOf(*node, current, read.scan), &current}, read.good);
    }
    const auto good = goodTexts_.find(*read.path);
    const std::string* clean = good == goodTexts_.end() ? nullptr : &good->second;
    for (const Patch& patch : basePatches(read.scan, base, clean)) {
        auto analysis = analyze(documents_, *read.path, &patch.text);
        const auto node = typeAt(*analysis, *read.path, patch.baseLo, patch.baseHi);
        read.owned.push_back(std::move(analysis));
        if (node) {
            const Analysis& typed = *read.owned.back();
            return typeItems(Typed{slotOf(*node, typed, read.scan), &typed}, read.good);
        }
    }
    return std::nullopt;
}

Items Server::memberItems(CompletionRead& read) {
    const Analysis* current = read.path ? &analysisOf(*read.path) : nullptr;
    read.good = read.path ? goodAnalysis(*read.path) : nullptr;
    const int base = baseStart(read.scan);
    // A lone name may be declared in an import only a whole program loads
    if (base >= 0 && base == read.scan.before - 1) {
        readScope(read);
    }
    if (auto named = namedItems(read, base, current)) {
        return std::move(*named);
    }
    if (base >= 0 && read.path) {
        if (auto typed = typedItems(read, base, *current)) {
            return std::move(*typed);
        }
    }
    readScope(read);
    Items items = expressionItems(read);
    addAnyMember(items, read);
    return items;
}

}  // namespace geas::lsp
