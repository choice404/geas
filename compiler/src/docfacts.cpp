// The first pass of geas doc, over the checked tree, see docbuilder.hpp
#include <algorithm>

#include "docbuilder.hpp"
#include "overloaded.hpp"

namespace geas::doc {

namespace {

std::string_view targetWord(AttrTarget target) {
    switch (target) {
        case AttrTarget::Contract: return "contract";
        case AttrTarget::Subcontract: return "subcontract";
        case AttrTarget::Pledge: return "pledge";
        case AttrTarget::Signal: return "signal";
        case AttrTarget::Remedy: return "remedy";
    }
    return "contract";
}

std::string_view latchWord(LatchState state) {
    switch (state) {
        case LatchState::Fulfilled: return "fulfilled";
        case LatchState::Pending: return "pending";
        case LatchState::Broken: return "broken";
    }
    return "pending";
}

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// What one pass over the root file reads by
class FactReader {
public:
    FactReader(const CheckedProgram& checked, std::string_view path)
        : program_{checked.program}, view_{checked.program} {
        for (const LoadedFile& file : program_.files) {
            ranges_.push_back(nav::FileRange{file.base, file.length});
        }
        facts_.file.source = std::string{path};
        if (!program_.files.empty()) {
            facts_.rootBase = program_.files.front().base;
            facts_.rootLength = program_.files.front().length;
        }
    }

    SourceFacts run() &&;

private:
    bool isRoot(std::int64_t lo) const {
        return lo >= facts_.rootBase && lo < facts_.rootBase + facts_.rootLength;
    }
    int line(std::int64_t lo) const { return lineAt(program_.text, ranges_, lo); }
    std::string intro() const;
    void readImports();
    void readDecl(const Decl& decl);
    void readAttribute(const AttributeDecl& attribute);
    void readProvisional(const ProvisionalDecl& provisional);
    void readContract(const ContractDecl& contract);
    int braceAfter(std::int64_t lo) const;
    std::vector<int> lineHeads(int open, int close) const;
    Requirements readRequirements(const RequirementsDecl& requirements) const;
    Amends readAmends(const AmendsDecl& amends) const;
    std::string amendItem(const AmendItem& item) const;

    const Program& program_;
    nav::TokenView view_;
    std::vector<nav::FileRange> ranges_;
    SourceFacts facts_;
};

// The comment the root file opens with, before any token, each comment of
// it on the line right after the one before
std::string FactReader::intro() const {
    std::string out;
    std::int64_t cursor = facts_.rootBase;
    for (const CommentSpan& comment : view_.comments()) {
        if (!isRoot(comment.lo)) {
            continue;
        }
        const std::string_view gap = view_.between(cursor, comment.lo);
        const auto breaks = std::ranges::count(gap, '\n');
        const bool isAdjacent = std::ranges::all_of(gap, isSpace) &&
                                (cursor == facts_.rootBase || breaks == 1);
        if (!isAdjacent) {
            break;
        }
        for (const std::string& text : nav::commentLines(view_.between(comment.lo, comment.hi),
                                                         comment.isBlock)) {
            out.append(out.empty() ? "" : "\n").append(text);
        }
        cursor = comment.hi;
    }
    return out;
}

// The root file's imports, each with the file it loaded
void FactReader::readImports() {
    for (const geas::Import& import : program_.ast.imports) {
        if (!isRoot(import.lo)) {
            continue;
        }
        std::string relative;
        for (const char c : import.path) {
            relative.push_back(c == '.' ? '/' : c);
        }
        relative.append(".geas");
        Import entry{import.path, {}};
        for (const LoadedFile& file : program_.files) {
            if (file.path == relative || file.path.ends_with("/" + relative)) {
                entry.file = file.path;
                break;
            }
        }
        facts_.file.imports.push_back(std::move(entry));
    }
}

void FactReader::readAttribute(const AttributeDecl& attribute) {
    const int name = view_.findName(attribute.lo, attribute.hi, attribute.name);
    std::string type;
    if (name >= 0 && view_.kind(name + 1) == TokenKind::Colon) {
        const int end = view_.skipType(name + 2);
        type = view_.join(name + 2, end);
    }
    facts_.file.attributes.push_back(Attribute{attribute.name, line(attribute.lo),
                                               docAt(view_, attribute.lo), std::move(type),
                                               std::string{targetWord(attribute.target)},
                                               attribute.isInternal});
}

void FactReader::readProvisional(const ProvisionalDecl& provisional) {
    Provisional entry{provisional.name, line(provisional.lo), docAt(view_, provisional.lo),
                      provisional.isInternal, {}};
    const int open = braceAfter(provisional.lo);
    const int close = view_.closerOf(open);
    for (int i = open + 1; i < close; ++i) {
        if (view_.kind(i) == TokenKind::KwClause) {
            entry.clauses.push_back(view_.lineSignature(i, false));
        }
    }
    facts_.file.provisionals.push_back(std::move(entry));
}

void FactReader::readDecl(const Decl& decl) {
    std::visit(Overloaded{
                   [&](const RecordDecl& d) {
                       facts_.file.records.push_back(
                           Record{d.name, line(d.lo), docAt(view_, d.lo), {}});
                   },
                   [&](const SumDecl& d) {
                       facts_.file.sums.push_back(Sum{d.name, line(d.lo), docAt(view_, d.lo), {}});
                   },
                   [&](const ProvisionalDecl& d) { readProvisional(d); },
                   [&](const ContractDecl& d) { readContract(d); },
                   [&](const AttributeDecl& d) { readAttribute(d); },
               },
               decl);
}

void FactReader::readContract(const ContractDecl& contract) {
    ContractFacts facts{contract.name, {}, {}, {}};
    for (const Member& member : contract.members) {
        if (const auto* incorporate = std::get_if<IncorporateDecl>(&member)) {
            facts.incorporates.push_back(incorporate->name);
        } else if (const auto* requirements = std::get_if<RequirementsDecl>(&member)) {
            facts.written = readRequirements(*requirements);
        } else if (const auto* amends = std::get_if<AmendsDecl>(&member)) {
            facts.amends.push_back(readAmends(*amends));
        }
    }
    facts_.contracts.push_back(std::move(facts));
}

// The written lines, each from its first token past the colon to the token
// before the next line's word or the closing brace
// The first brace at or after an offset, the one a block opens with
int FactReader::braceAfter(std::int64_t lo) const {
    int open = view_.firstAtOrAfter(lo);
    while (open < view_.count() && view_.kind(open) != TokenKind::LBrace) {
        ++open;
    }
    return open;
}

// The word of every requirements line between a block's braces, then the
// closing brace
std::vector<int> FactReader::lineHeads(int open, int close) const {
    std::vector<int> heads;
    for (int i = open + 1; i < close; ++i) {
        const bool isWord = view_.text(i) == "fulfill" || view_.text(i) == "partial" ||
                            view_.kind(i) == TokenKind::KwBreak;
        if (isWord && view_.kind(i + 1) == TokenKind::Colon) {
            heads.push_back(i);
        }
    }
    heads.push_back(close);
    return heads;
}

// The written lines, each from its first token past the colon to the token
// before the next line's word or the closing brace
Requirements FactReader::readRequirements(const RequirementsDecl& requirements) const {
    Requirements out;
    out.isWritten = true;
    out.line = line(requirements.lo);
    const int open = braceAfter(requirements.lo);
    const std::vector<int> heads = lineHeads(open, view_.closerOf(open));
    const auto& tokens = view_.tokens();
    for (std::size_t k = 0; k + 1 < heads.size(); ++k) {
        const int first = heads[k] + 2;
        const int last = heads[k + 1] - 1;
        if (first > last) {
            continue;
        }
        std::string text = spanText(view_, tokens[static_cast<std::size_t>(first)].lo,
                                    tokens[static_cast<std::size_t>(last)].hi);
        const std::string_view word = view_.text(heads[k]);
        (word == "fulfill" ? out.fulfill : word == "partial" ? out.partial : out.breakLine) =
            std::move(text);
    }
    return out;
}

std::string FactReader::amendItem(const AmendItem& item) const {
    return std::visit(
        Overloaded{
            [&](const AmendVow& vow) {
                const Expr& value = program_.ast.expr(vow.value);
                return "vow " + vow.name + " = " + spanText(view_, value.lo, value.hi);
            },
            [](const AmendRename& rename) { return "rename " + rename.from + " -> " + rename.to; },
            [](const AmendRetire& retire) { return "retire " + retire.name; },
            [](const AmendLatch& latch) {
                return "latch " + latch.name + " as " + std::string{latchWord(latch.state)};
            },
            [](const AmendRestart&) { return std::string{"restart course"}; },
        },
        item);
}

Amends FactReader::readAmends(const AmendsDecl& amends) const {
    Amends out{amends.version, line(amends.lo), {}};
    for (const AmendItem& item : amends.items) {
        out.items.push_back(amendItem(item));
    }
    return out;
}

SourceFacts FactReader::run() && {
    facts_.file.intro = intro();
    readImports();
    for (const Decl& decl : program_.ast.decls) {
        const std::int64_t lo = std::visit([](const auto& d) { return d.lo; }, decl);
        const std::int64_t hi = std::visit([](const auto& d) { return d.hi; }, decl);
        // A declaration the loader adds itself spans nothing
        if (isRoot(lo) && hi > lo) {
            readDecl(decl);
        }
    }
    return std::move(facts_);
}

}  // namespace

SourceFacts collectFacts(const CheckedProgram& checked, std::string_view path) {
    return FactReader{checked, path}.run();
}

std::string spanText(const nav::TokenView& view, std::int64_t lo, std::int64_t hi) {
    std::string out;
    std::int64_t previous = -1;
    for (int i = view.firstAtOrAfter(lo); i < view.count(); ++i) {
        const Token& token = view.tokens()[static_cast<std::size_t>(i)];
        if (token.hi > hi) {
            break;
        }
        if (previous >= 0 && token.lo > previous) {
            out.push_back(' ');
        }
        out.append(view.text(token));
        previous = token.hi;
    }
    return out;
}

std::string docAt(const nav::TokenView& view, std::int64_t lo) {
    return view.docAbove(view.firstAtOrAfter(lo));
}

int lineAt(std::string_view text, const std::vector<nav::FileRange>& files, std::int64_t offset) {
    for (const nav::FileRange& file : files) {
        if (offset < file.base || offset > file.base + file.length) {
            continue;
        }
        const std::string_view before = text.substr(static_cast<std::size_t>(file.base),
                                                    static_cast<std::size_t>(offset - file.base));
        return static_cast<int>(std::ranges::count(before, '\n')) + 1;
    }
    return 0;
}

}  // namespace geas::doc
