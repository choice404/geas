// The items of every place but a member read and an import: the names the
// scan found in scope, the members of the contract around the cursor, the
// labels a call or a record literal takes, the columns of a Store call, the
// globals, the builtin words, and the keywords, see lspserver.hpp
#include <algorithm>

#include "lspserver.hpp"
#include "vocabulary.hpp"
#include "vocabularydocs.hpp"

namespace geas::lsp {

namespace {

using nav::DeclKind;

std::vector<const Analysis*> sourcesOf(const CompletionRead& read) {
    std::vector<const Analysis*> sources;
    for (const Analysis* analysis : {read.scope, read.good}) {
        if (analysis != nullptr) {
            sources.push_back(analysis);
        }
    }
    return sources;
}

const Frame* innermost(const Scan& scan, FrameKind kind) {
    for (auto frame = scan.frames.rbegin(); frame != scan.frames.rend(); ++frame) {
        if (frame->kind == kind) {
            return &*frame;
        }
    }
    return nullptr;
}

std::string contractOf(const Scan& scan) {
    const Frame* contract = innermost(scan, FrameKind::Contract);
    return contract == nullptr ? std::string{} : contract->name;
}

std::int64_t baseOf(const Analysis& analysis, const std::string& path) {
    for (const LoadedFile& file : analysis.partial.checked.program.files) {
        if (absolutePath(file.path) == path) {
            return file.base;
        }
    }
    return -1;
}

bool isGlobalName(const CompletionRead& read, std::string_view name) {
    const bool isWord = name == word::some || name == word::none || name == word::ok ||
                        name == word::err || name == "_";
    const auto isDeclared = [&](const Analysis* analysis) {
        return findDecl(analysis->index, name, {DeclKind::Variant, DeclKind::Record}) >= 0;
    };
    return isWord || std::ranges::any_of(sourcesOf(read), isDeclared);
}

// A name the scan found bound, with the line the index gives it when the
// scope analysis read its declaration
Item localItem(const CompletionRead& read, const Binding& bind) {
    const std::int64_t base =
        read.scope != nullptr && read.path ? baseOf(*read.scope, *read.path) : -1;
    if (base >= 0) {
        for (const nav::Decl& decl : read.scope->index.decls) {
            const bool isLocal = decl.kind == DeclKind::Local || decl.kind == DeclKind::Param;
            if (isLocal && decl.lo == base + bind.lo && decl.name == bind.name) {
                return declItem(decl, Rank::Local);
            }
        }
    }
    const std::string line = "let " + bind.name;
    return Item{bind.name, itemkind::variable, line, "```geas\n" + line + "\n```", Rank::Local,
                {}, {}};
}

// The names in scope, the innermost binding of a name first
void addLocals(Items& items, const CompletionRead& read) {
    for (auto frame = read.scan.frames.rbegin(); frame != read.scan.frames.rend(); ++frame) {
        for (auto bind = frame->binds.rbegin(); bind != frame->binds.rend(); ++bind) {
            if (bind->lo < read.scan.wordLo && !isGlobalName(read, bind->name)) {
                items.push_back(localItem(read, *bind));
            }
        }
    }
}

void addOwn(Items& items, const CompletionRead& read, std::initializer_list<DeclKind> kinds) {
    const std::string contract = contractOf(read.scan);
    for (const Analysis* analysis : sourcesOf(read)) {
        addMembers(items, analysis->index, contract, {DeclKind::Contract}, kinds, Rank::Member);
    }
}

// The atoms of a requirements block: subcontracts, loose pledges, loose signals
void addAtoms(Items& items, const CompletionRead& read) {
    const std::string contract = contractOf(read.scan);
    for (const Analysis* analysis : sourcesOf(read)) {
        const nav::Index& index = analysis->index;
        const int owner = findDecl(index, contract, {DeclKind::Contract});
        for (const int member : membersOf(index, owner, {DeclKind::Subcontract, DeclKind::Pledge,
                                                         DeclKind::Signal})) {
            const nav::Decl& decl = index.decls[static_cast<std::size_t>(member)];
            if (decl.owner == owner) {
                items.push_back(declItem(decl, Rank::Member));
            }
        }
    }
}

void addAll(Items& items, const CompletionRead& read, std::initializer_list<DeclKind> kinds) {
    for (const Analysis* analysis : sourcesOf(read)) {
        addGlobals(items, analysis->index, kinds);
    }
}

// The parameters of every declaration a callee names
void addParams(Items& items, const CompletionRead& read, std::string_view callee,
               std::initializer_list<DeclKind> kinds) {
    for (const Analysis* analysis : sourcesOf(read)) {
        for (const nav::Decl& decl : analysis->index.decls) {
            if (decl.name != callee || std::ranges::find(kinds, decl.kind) == kinds.end()) {
                continue;
            }
            for (const int param : decl.params) {
                items.push_back(declItem(analysis->index.decls[static_cast<std::size_t>(param)],
                                         Rank::Label));
            }
        }
    }
}

// The labels of the call the cursor opens an argument of: a sign's vows or
// the callee's parameters
void addLabels(Items& items, const CompletionRead& read) {
    const Scan& scan = read.scan;
    const Frame& top = scan.frames.back();
    const TokenKind last = tokenKind(scan, scan.before);
    if (top.kind != FrameKind::Paren || (last != TokenKind::LParen && last != TokenKind::Comma)) {
        return;
    }
    const int callee = top.open - 1;
    const bool isMember = tokenKind(scan, callee - 1) == TokenKind::Dot;
    if (isMember && tokenText(scan, callee) == word::sign) {
        for (const Analysis* analysis : sourcesOf(read)) {
            addMembers(items, analysis->index, tokenText(scan, callee - 2), {DeclKind::Contract},
                       {DeclKind::Vow}, Rank::Label);
        }
        return;
    }
    if (isMember) {
        return addParams(items, read, tokenText(scan, callee), {DeclKind::Pledge, DeclKind::Signal});
    }
    addParams(items, read, tokenText(scan, callee),
              {DeclKind::Clause, DeclKind::Pledge, DeclKind::Variant, DeclKind::Signal});
}

// The columns of the schema a Store call names first, and its orderings
void addColumns(Items& items, const CompletionRead& read) {
    const Scan& scan = read.scan;
    for (const Frame& frame : scan.frames) {
        const bool isStore = frame.kind == FrameKind::Paren &&
                             tokenKind(scan, frame.open - 2) == TokenKind::Dot &&
                             tokenText(scan, frame.open - 3) == "Store";
        if (!isStore) {
            continue;
        }
        for (const Analysis* analysis : sourcesOf(read)) {
            addMembers(items, analysis->index, tokenText(scan, frame.open + 1),
                       {DeclKind::Schema}, {DeclKind::Column}, Rank::Label);
        }
        for (const std::string_view order : {"asc", "desc", "limit"}) {
            items.push_back(builtinItem(order, order, itemkind::function, Rank::Builtin));
        }
    }
}

// The fields of the record literal the cursor names a field of
void addFields(Items& items, const CompletionRead& read) {
    const Frame& top = read.scan.frames.back();
    const TokenKind last = tokenKind(read.scan, read.scan.before);
    const std::int64_t lastHi =
        read.scan.before < 0 ? 0 : read.scan.tokens[static_cast<std::size_t>(read.scan.before)].hi;
    const std::string_view between = read.scan.text.substr(
        static_cast<std::size_t>(lastHi), static_cast<std::size_t>(read.scan.wordLo - lastHi));
    const bool isFieldStart = read.scan.before == top.open || last == TokenKind::Comma ||
                              between.find('\n') != std::string_view::npos;
    if (top.kind != FrameKind::Literal || !isFieldStart) {
        return;
    }
    for (const Analysis* analysis : sourcesOf(read)) {
        addMembers(items, analysis->index, top.name, {DeclKind::Record, DeclKind::Schema},
                   {DeclKind::Field, DeclKind::Column}, Rank::Label);
    }
}

// Store in a contract holding a schema, Process where std.process is imported
void addLibraries(Items& items, const CompletionRead& read) {
    const std::string contract = contractOf(read.scan);
    const auto hasSchema = [&](const Analysis* analysis) {
        const nav::Index& index = analysis->index;
        return !membersOf(index, findDecl(index, contract, {DeclKind::Contract}),
                          {DeclKind::Schema}).empty();
    };
    if (std::ranges::any_of(sourcesOf(read), hasSchema)) {
        items.push_back(builtinItem("Store", "Store", itemkind::module, Rank::Builtin));
    }
    if (read.scan.text.find("std.process") != std::string_view::npos) {
        items.push_back(builtinItem("Process", "Process", itemkind::module, Rank::Builtin));
    }
}

void addTypes(Items& items, const CompletionRead& read) {
    const Items builtin = builtinTypeItems();
    items.insert(items.end(), builtin.begin(), builtin.end());
    addAll(items, read, {DeclKind::Record, DeclKind::Sum, DeclKind::Contract, DeclKind::Schema});
}

void addAttributeKeys(Items& items, const CompletionRead& read) {
    for (const std::string_view key : {word::version, word::term, word::abi, word::symbol}) {
        items.push_back(builtinItem(key, key, itemkind::property, Rank::Builtin));
    }
    addAll(items, read, {DeclKind::Attribute});
}

}  // namespace

Items Server::expressionItems(const CompletionRead& read) {
    Items items;
    addLocals(items, read);
    addLabels(items, read);
    addFields(items, read);
    addColumns(items, read);
    if (read.spot.isInCourse) {
        addOwn(items, read, {DeclKind::Vow, DeclKind::Clause, DeclKind::Schema, DeclKind::Pledge,
                             DeclKind::Signal});
    } else {
        addOwn(items, read, {DeclKind::Vow, DeclKind::Clause, DeclKind::Schema});
    }
    addAll(items, read, {DeclKind::Record, DeclKind::Variant, DeclKind::Contract, DeclKind::Schema});
    const Items builtin = builtinValueItems(read.spot.isInCourse);
    items.insert(items.end(), builtin.begin(), builtin.end());
    addLibraries(items, read);
    return items;
}

Items Server::scopeItems(CompletionRead& read) {
    Items items = keywordItems(read.scan, read.spot);
    const Frame* amends = innermost(read.scan, FrameKind::Amends);
    switch (read.spot.place) {
        case Place::Type: addTypes(items, read); break;
        case Place::AttrType:
            for (const std::string_view type : {"Int", "Float", "Bool", "String", "Duration"}) {
                items.push_back(builtinItem(type, type, itemkind::typeParameter, Rank::Builtin));
            }
            break;
        case Place::AttrKey: addAttributeKeys(items, read); break;
        case Place::TopHeader:
            addTypes(items, read);
            addAll(items, read, {DeclKind::Variant, DeclKind::Provisional});
            break;
        case Place::ContractHeader:
            addOwn(items, read, {DeclKind::Vow, DeclKind::Pledge, DeclKind::Clause,
                                 DeclKind::Signal, DeclKind::Subcontract, DeclKind::Schema});
            addTypes(items, read);
            addAll(items, read, {DeclKind::Variant, DeclKind::Provisional});
            break;
        case Place::Requirements: addAtoms(items, read); break;
        case Place::Amends: {
            const Items recorded = recordedItems(read.path.value_or(""), contractOf(read.scan),
                                                 amends == nullptr ? "" : amends->name, false);
            items.insert(items.end(), recorded.begin(), recorded.end());
            addOwn(items, read, {DeclKind::Vow, DeclKind::Pledge, DeclKind::Signal,
                                 DeclKind::Subcontract, DeclKind::Remedy});
            const Items values = expressionItems(read);
            items.insert(items.end(), values.begin(), values.end());
            break;
        }
        case Place::Expression: {
            const Items values = expressionItems(read);
            items.insert(items.end(), values.begin(), values.end());
            break;
        }
        default: break;
    }
    return items;
}

}  // namespace geas::lsp
