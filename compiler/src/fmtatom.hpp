// The formatter's working form of a source file. Every token and every
// comment becomes an atom in source order, each carrying how many line
// breaks stood before it and the role the token plays where the bare kind
// is not enough to space it: a "<" that opens type arguments against one
// that compares, a "-" that negates against one that subtracts, a "[" that
// opens attributes against one that indexes, and what a "{" opens. The
// formatter never adds, drops, or reorders an atom, it only decides the
// whitespace between them, which is how the meaning of a file survives it
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "lexer.hpp"
#include "token.hpp"

namespace geas {

// What an atom is: a token, a line comment, or a block comment
enum class AtomKind {
    Token,
    LineComment,
    BlockComment,
};

// What a bracket token opens or closes, decided once from its neighbours
enum class BracketKind {
    None,
    Paren,
    Bracket,
    // A record literal, a record declaration, or a schema, fields inside
    Fields,
    // A contract, subcontract, or provisional clause body, members inside
    Members,
    // A requirements block, labelled policy lines inside
    Requirements,
    // Every other brace, statements, arms, or amends items inside
    Statements,
};

// The role a token plays where its kind leaves the spacing open
enum class Role {
    Plain,
    GenericOpen,
    GenericClose,
    UnaryMinus,
    AttributeOpen,
    IndexOpen,
    // A name read after ".", a keyword included, as in x.break()
    Member,
};

// One token or comment over the byte span [lo, hi)
struct Atom {
    AtomKind kind;
    TokenKind token;
    std::int64_t lo;
    std::int64_t hi;
    // Line breaks between the previous atom and this one in the source
    int breaksBefore;
    // The column the atom started at in the source, counted in scalars
    std::int64_t sourceColumn;
    // The lexer's mark, a line break somewhere before this token
    bool hasNewlineBefore;
    // A break the formatter adds to fold a long line, never a source break
    bool isFoldBreak;
    Role role;
    BracketKind bracket;
    // A declaration's body brace, its lines indented from where the
    // declaration starts rather than from the term line it opens on
    bool isAnchored;
};

// The atoms of one file and the text their spans index
struct AtomStream {
    std::string_view text;
    std::vector<Atom> atoms;
};

/**
 * Builds the atom stream of a lexed file: tokens and comments merged in
 * source order, the line breaks before each, and every token's role.
 * @params text - the source, lexed - its lex result with the comments kept
 * @returns {AtomStream} - the atoms, the end of input token left out
 */
AtomStream buildAtoms(std::string_view text, const LexResult& lexed);

/**
 * The source text of an atom.
 * @params stream - the atoms and their text, atom - the atom to read
 * @returns {std::string_view} - the bytes the atom spans
 */
std::string_view atomText(const AtomStream& stream, const Atom& atom);

/**
 * Whether a token kind opens a bracket, "(", "[", or "{".
 * @params kind - the kind to test
 * @returns {bool} - true for an opener
 */
bool isOpener(TokenKind kind);

/**
 * Whether a token kind closes a bracket, ")", "]", or "}".
 * @params kind - the kind to test
 * @returns {bool} - true for a closer
 */
bool isCloser(TokenKind kind);

/**
 * Whether a token ends a value, so a "(" after it calls and a "-" after it
 * subtracts.
 * @params atom - the token atom to test
 * @returns {bool} - true when the token can end an operand
 */
bool endsValue(const Atom& atom);

/**
 * Whether a token at the end of a line carries its statement on to the next
 * line: a binary operator, "=", "->", ".", ":", or a "," outside any bracket.
 * @params atom - the last token of a line, inner - what the innermost open bracket holds
 * @returns {bool} - true when the next line continues the statement
 */
bool continuesLine(const Atom& atom, BracketKind inner);

/**
 * Whether a token at the start of a line continues the line above, the term
 * keywords and the "or" of a sum declaration.
 * @params kind - the first token of a line
 * @returns {bool} - true for within, after, retry, and or
 */
bool startsContinuation(TokenKind kind);

}  // namespace geas
