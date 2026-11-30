// Folding a line past the width limit. A line folds at a bracket that opens
// and closes on it and holds a comma outside any type arguments: the
// parentheses of a call or a signature, the brackets of a list, or the
// braces of a record literal or a schema. The outermost such bracket folds,
// the one with the most inside when several sit side by side, one item to
// a line and the closer on a line of its own. Only these breaks are safe
// anywhere, since a line break inside parentheses and brackets ends nothing
// and a record literal never reads one. A requirements line with no such
// bracket folds after its outermost "||" operators, or its "&&" operators
// when it has none, since a line ending in an operator carries on
#include "fmtlayout.hpp"

#include <optional>

namespace geas {

namespace {

// A bracket that opens and closes on one line, where its commas sit, and
// how deep it nests among the line's brackets
struct FoldSite {
    std::size_t opener;
    std::size_t closer;
    std::vector<std::size_t> commas;
    int depth;
};

bool canFold(BracketKind kind) {
    return kind == BracketKind::Paren || kind == BracketKind::Bracket ||
           kind == BracketKind::Fields;
}

// An open bracket during the site scan, its commas and type argument depth
struct ScanEntry {
    std::size_t opener;
    std::vector<std::size_t> commas;
    int generics;
};

void noteToken(const Atom& atom, std::size_t i, std::vector<ScanEntry>& open,
               std::vector<FoldSite>& sites) {
    if (isOpener(atom.token)) {
        open.push_back(ScanEntry{i, {}, 0});
        return;
    }
    if (open.empty()) {
        return;
    }
    ScanEntry& top = open.back();
    if (atom.role == Role::GenericOpen) {
        ++top.generics;
    } else if (atom.role == Role::GenericClose && top.generics > 0) {
        --top.generics;
    } else if (atom.token == TokenKind::Comma && top.generics == 0) {
        top.commas.push_back(i);
    } else if (isCloser(atom.token)) {
        const int depth = static_cast<int>(open.size()) - 1;
        sites.push_back(FoldSite{top.opener, i, std::move(top.commas), depth});
        open.pop_back();
    }
}

// Every foldable bracket of a line that holds at least one comma
std::vector<FoldSite> foldSites(const AtomStream& stream, const Line& line) {
    std::vector<ScanEntry> open;
    std::vector<FoldSite> sites;
    for (std::size_t i = line.first; i < line.last; ++i) {
        const Atom& atom = stream.atoms[i];
        if (atom.kind == AtomKind::Token) {
            noteToken(atom, i, open, sites);
        }
    }
    std::vector<FoldSite> foldable;
    for (FoldSite& site : sites) {
        if (canFold(stream.atoms[site.opener].bracket) && !site.commas.empty()) {
            foldable.push_back(std::move(site));
        }
    }
    return foldable;
}

// The outermost site, the widest of those side by side, the first on a tie
std::optional<FoldSite> pickSite(std::vector<FoldSite> sites) {
    std::optional<FoldSite> best;
    for (FoldSite& site : sites) {
        if (!best || site.depth < best->depth) {
            best = std::move(site);
            continue;
        }
        const bool isWider = site.closer - site.opener > best->closer - best->opener;
        if (site.depth == best->depth && isWider) {
            best = std::move(site);
        }
    }
    return best;
}

void foldSite(AtomStream& stream, const FoldSite& site) {
    stream.atoms[site.opener + 1].isFoldBreak = true;
    for (const std::size_t comma : site.commas) {
        stream.atoms[comma + 1].isFoldBreak = true;
    }
    stream.atoms[site.closer].isFoldBreak = true;
}

// The outermost "||" of a requirements line, or its outermost "&&"
std::vector<std::size_t> policyBreaks(const AtomStream& stream, const Line& line) {
    std::vector<std::size_t> ors;
    std::vector<std::size_t> ands;
    int depth = 0;
    for (std::size_t i = line.first; i + 1 < line.last; ++i) {
        const Atom& atom = stream.atoms[i];
        if (atom.kind != AtomKind::Token) {
            continue;
        }
        if (isOpener(atom.token)) {
            ++depth;
        } else if (isCloser(atom.token)) {
            --depth;
        } else if (depth == 0 && atom.token == TokenKind::OrOr) {
            ors.push_back(i);
        } else if (depth == 0 && atom.token == TokenKind::AndAnd) {
            ands.push_back(i);
        }
    }
    return ors.empty() ? ands : ors;
}

bool foldLine(AtomStream& stream, const Line& line) {
    if (const std::optional<FoldSite> site = pickSite(foldSites(stream, line))) {
        foldSite(stream, *site);
        return true;
    }
    if (line.context != BracketKind::Requirements) {
        return false;
    }
    const std::vector<std::size_t> breaks = policyBreaks(stream, line);
    for (const std::size_t op : breaks) {
        stream.atoms[op + 1].isFoldBreak = true;
    }
    return !breaks.empty();
}

}  // namespace

bool foldLongLines(AtomStream& stream, const std::vector<Line>& lines, std::int64_t width) {
    bool hasFolded = false;
    for (const Line& line : lines) {
        const RenderedLine rendered = renderLine(stream, line);
        if (rendered.codeWidth <= width || rendered.hasMultilineComment) {
            continue;
        }
        if (foldLine(stream, line)) {
            hasFolded = true;
        }
    }
    return hasFolded;
}

}  // namespace geas
