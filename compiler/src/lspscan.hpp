// What completion reads off the tokens of a buffer that may not parse. The
// scan lexes the text and walks its tokens up to the cursor keeping a stack
// of frames, one per open brace, paren, bracket, or type argument list,
// each brace classified by the declaration or statement that opened it: a
// contract body, a pledge body, a match's arms, a record literal. Every
// frame keeps where its current statement starts and the names its
// statements bind, lets, a for's variable, a body's parameters, and an arm's
// pattern, so the names in scope at the cursor come from the text as typed,
// with no parse behind it
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lexer.hpp"

namespace geas::lsp {

enum class FrameKind {
    Top,
    Contract,
    Record,
    Provisional,
    Subcontract,
    Callable,
    Course,
    Requirements,
    Amends,
    Block,
    Match,
    Select,
    Literal,
    Paren,
    Bracket,
    Angle,
};

// A name a statement binds and the offset of its token
struct Binding {
    std::string name;
    std::int64_t lo;
};

// One open frame: its kind, its opening token, the first token of the
// statement it is in the middle of, the name it goes by, a contract's, a
// callable's, a record literal's, or an amends block's version, the
// names bound in it so far, and the commas met right inside it
struct Frame {
    FrameKind kind;
    int open = -1;
    int statement = -1;
    std::string name;
    std::vector<Binding> binds;
    int commas = 0;
};

// The buffer at the cursor. The word is the name being typed, from its
// first byte to the cursor, empty when the cursor follows no name; before
// is the last token ending at or before the word
struct Scan {
    std::string_view text;
    std::vector<Token> tokens;
    std::vector<Frame> frames;
    std::int64_t cursor = 0;
    std::int64_t wordLo = 0;
    int before = -1;
    bool isQuiet = false;
};

// A contract member as the text names it: its contract, its keyword, and
// its name, the version of an amends block, empty for requirements or a course
struct MemberKey {
    std::string contract;
    TokenKind keyword;
    std::string name;
};

/**
 * Scans a buffer up to a cursor.
 * @params text - the whole buffer, cursor - a byte offset into it
 * @returns {Scan} - the tokens, the frames open at the cursor, the word, and
 * whether the cursor sits in a string or a comment
 */
Scan scanAt(std::string_view text, std::int64_t cursor);

/**
 * Walks the tokens of a scan up to its before token and leaves the frames
 * open there.
 * @params scan - a scan with its text, tokens, and before set
 */
void walkFrames(Scan& scan);

/**
 * The token heading a statement, past internal.
 * @params scan - the scan, statement - the statement's first token
 * @returns {int} - the head token's index
 */
int statementHead(const Scan& scan, int statement);

/**
 * The name a member goes by after its keyword, a name or an amends version.
 * @params scan - the scan, head - the keyword's index
 * @returns {std::string} - the name, empty when none follows
 */
std::string memberNameAt(const Scan& scan, int head);

/**
 * The spelling of a token.
 * @params scan - the scan, index - a token index
 * @returns {std::string_view} - its text, empty past either end
 */
std::string_view tokenText(const Scan& scan, int index);

/**
 * The kind of a token.
 * @params scan - the scan, index - a token index
 * @returns {TokenKind} - its kind, Eof past either end
 */
TokenKind tokenKind(const Scan& scan, int index);

/**
 * The innermost frame that holds statements, past every bracket, type
 * argument list, and record literal open inside the current statement.
 * @params scan - the scan
 * @returns {int} - the frame's index in scan.frames
 */
int statementFrame(const Scan& scan);

/**
 * The contract member the cursor sits in, when it sits in a contract.
 * @params scan - the scan
 * @returns {std::optional<MemberKey>} - the member, nothing outside every contract
 */
std::optional<MemberKey> memberAt(const Scan& scan);

/**
 * Where a member ends in another text of the same file: the first byte of
 * the member after it in its contract, or of the brace closing the contract.
 * @params text - the other text, key - the member
 * @returns {std::optional<std::int64_t>} - the offset, nothing when the text has no such member
 */
std::optional<std::int64_t> memberEndIn(std::string_view text, const MemberKey& key);

/**
 * Whether a token kind names a member at the start of a contract statement.
 * @params kind - the kind
 * @returns {bool} - true for vow, pledge, clause, and the other member keywords
 */
bool isMemberKeyword(TokenKind kind);

}  // namespace geas::lsp
