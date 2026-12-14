// The items completion offers out of a name index and the builtin table,
// and the list a client reads, see lspcomplete.hpp
#include <algorithm>
#include <map>

#include "lspcomplete.hpp"
#include "vocabulary.hpp"
#include "vocabularydocs.hpp"

namespace geas::lsp {

namespace {

using nav::DeclKind;

int kindOf(DeclKind kind) {
    switch (kind) {
        case DeclKind::Record:
        case DeclKind::Schema: return itemkind::structKind;
        case DeclKind::Sum: return itemkind::enumKind;
        case DeclKind::Variant: return itemkind::enumMember;
        case DeclKind::Field:
        case DeclKind::Column: return itemkind::field;
        case DeclKind::Provisional: return itemkind::interface;
        case DeclKind::Contract: return itemkind::contractClass;
        case DeclKind::Attribute:
        case DeclKind::Vow: return itemkind::property;
        case DeclKind::ProvisionalClause:
        case DeclKind::Pledge:
        case DeclKind::Remedy: return itemkind::method;
        case DeclKind::Clause: return itemkind::function;
        case DeclKind::Subcontract:
        case DeclKind::File: return itemkind::module;
        case DeclKind::Signal: return itemkind::event;
        case DeclKind::Param:
        case DeclKind::Local: return itemkind::variable;
    }
    return itemkind::variable;
}

bool isKindIn(DeclKind kind, std::initializer_list<DeclKind> kinds) {
    return std::ranges::find(kinds, kind) != kinds.end();
}

std::string codeBlock(std::string_view signature) {
    return "```geas\n" + std::string{signature} + "\n```";
}

json::Value markdown(std::string_view value) {
    return json::makeObject({{"kind", json::makeString("markdown")},
                             {"value", json::makeString(value)}});
}

// The item as the protocol spells it
json::Value itemJSON(const Item& item, std::string_view text, std::int64_t cursor,
                     Encoding encoding) {
    const char rank = static_cast<char>('0' + static_cast<int>(item.rank));
    json::Value out = json::makeObject({
        {"label", json::makeString(item.label)},
        {"kind", json::makeNumber(item.kind)},
        {"detail", json::makeString(item.detail)},
        {"documentation", markdown(item.doc)},
        {"sortText", json::makeString(std::string(1, rank) + item.label)},
    });
    if (item.replaceLo) {
        out.set("filterText", json::makeString(item.filter));
        out.set("textEdit", json::makeObject({
                                {"range", rangeJSON(text, *item.replaceLo, cursor, encoding)},
                                {"newText", json::makeString(item.label)},
                            }));
    }
    return out;
}

}  // namespace

std::string declMarkdown(const nav::Decl& decl) {
    std::string out = codeBlock(decl.signature);
    if (!decl.detail.empty()) {
        out.append("\n\n").append(decl.detail);
    }
    if (!decl.doc.empty()) {
        out.append("\n\n").append(decl.doc);
    }
    return out;
}

Item declItem(const nav::Decl& decl, Rank rank) {
    return Item{decl.name, kindOf(decl.kind), decl.signature, declMarkdown(decl), rank, {}, {}};
}

Item builtinItem(std::string_view name, std::string_view label, int kind, Rank rank) {
    const BuiltinDoc* doc = builtinDoc(name);
    if (doc == nullptr) {
        return Item{std::string{label}, kind, std::string{label}, codeBlock(label), rank, {}, {}};
    }
    return Item{std::string{label}, kind, std::string{doc->signature},
                codeBlock(doc->signature) + "\n\n" + std::string{doc->text}, rank, {}, {}};
}

Items builtinTypeItems() {
    Items items;
    for (const std::string_view name : builtinComposites) {
        items.push_back(builtinItem(name, name, itemkind::typeParameter, Rank::Builtin));
    }
    for (const auto& [name, kind] : builtinScalars) {
        items.push_back(builtinItem(name, name, itemkind::typeParameter, Rank::Builtin));
    }
    items.push_back(builtinItem(word::storeError, word::storeError, itemkind::typeParameter,
                                Rank::Builtin));
    items.push_back(builtinItem("PartialResult", "PartialResult", itemkind::structKind,
                                Rank::Builtin));
    return items;
}

Items builtinValueItems(bool isInCourse) {
    Items items;
    for (const std::string_view name : {word::len, word::bytes, word::text, word::byteList}) {
        items.push_back(builtinItem(name, name, itemkind::function, Rank::Builtin));
    }
    for (const std::string_view name : {word::some, word::ok, word::err, word::none}) {
        items.push_back(builtinItem(name, name, itemkind::constructor, Rank::Builtin));
    }
    for (const std::string_view name : builtinComposites) {
        items.push_back(builtinItem(name, name, itemkind::typeParameter, Rank::Builtin));
    }
    items.push_back(builtinItem("mut", "mut", itemkind::function, Rank::Builtin));
    items.push_back(builtinItem("Unit", "Unit", itemkind::value, Rank::Builtin));
    if (isInCourse) {
        items.push_back(builtinItem(word::now, word::now, itemkind::function, Rank::Builtin));
    }
    return items;
}

int findDecl(const nav::Index& index, std::string_view name, std::initializer_list<DeclKind> kinds) {
    for (std::size_t i = 0; i < index.decls.size(); ++i) {
        if (index.decls[i].name == name && isKindIn(index.decls[i].kind, kinds)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<int> membersOf(const nav::Index& index, int owner, std::initializer_list<DeclKind> kinds) {
    std::vector<int> found;
    if (owner < 0) {
        return found;
    }
    for (std::size_t i = 0; i < index.decls.size(); ++i) {
        const nav::Decl& decl = index.decls[i];
        const int parent = decl.owner;
        const bool isInSub = parent >= 0 &&
                             index.decls[static_cast<std::size_t>(parent)].kind ==
                                 DeclKind::Subcontract &&
                             index.decls[static_cast<std::size_t>(parent)].owner == owner;
        if ((parent == owner || isInSub) && isKindIn(decl.kind, kinds)) {
            found.push_back(static_cast<int>(i));
        }
    }
    return found;
}

void addGlobals(Items& items, const nav::Index& index, std::initializer_list<DeclKind> kinds) {
    for (const nav::Decl& decl : index.decls) {
        const bool isGlobal = decl.owner < 0 || decl.kind == DeclKind::Variant ||
                              decl.kind == DeclKind::Schema;
        if (isGlobal && isKindIn(decl.kind, kinds) && decl.kind != DeclKind::Local) {
            items.push_back(declItem(decl, Rank::Global));
        }
    }
}

void addMembers(Items& items, const nav::Index& index, std::string_view owner,
                std::initializer_list<DeclKind> ownerKinds, std::initializer_list<DeclKind> kinds,
                Rank rank) {
    const int id = findDecl(index, owner, ownerKinds);
    for (const int member : membersOf(index, id, kinds)) {
        items.push_back(declItem(index.decls[static_cast<std::size_t>(member)], rank));
    }
}

json::Value completionList(Items items, std::string_view text, std::int64_t cursor,
                           Encoding encoding) {
    std::stable_sort(items.begin(), items.end(),
                     [](const Item& a, const Item& b) { return a.rank < b.rank; });
    std::map<std::string, const Item*> chosen;
    for (const Item& item : items) {
        if (!item.label.empty()) {
            chosen.emplace(item.label, &item);
        }
    }
    std::vector<const Item*> ordered;
    for (const auto& [label, item] : chosen) {
        ordered.push_back(item);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const Item* a, const Item* b) { return a->rank < b->rank; });
    json::Value list = json::makeArray();
    for (const Item* item : ordered) {
        list.items.push_back(itemJSON(*item, text, cursor, encoding));
    }
    return json::makeObject({{"isIncomplete", json::makeBool(false)}, {"items", std::move(list)}});
}

}  // namespace geas::lsp
