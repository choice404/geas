// The pieces of textDocument/completion: what an offered word carries, the
// place the cursor sits in read off a scan, the words each place offers,
// and the declarations a name index offers, see lspserver.hpp for the
// request itself. Every item carries the line a hover shows as its detail
// and the hover's markdown as its documentation
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"
#include "lspscan.hpp"
#include "lsptext.hpp"
#include "navindex.hpp"

namespace geas::lsp {

// The CompletionItemKind numbers of the protocol the server answers with
namespace itemkind {
inline constexpr int method = 2;
inline constexpr int function = 3;
inline constexpr int constructor = 4;
inline constexpr int field = 5;
inline constexpr int variable = 6;
inline constexpr int contractClass = 7;
inline constexpr int interface = 8;
inline constexpr int module = 9;
inline constexpr int property = 10;
inline constexpr int value = 12;
inline constexpr int enumKind = 13;
inline constexpr int keyword = 14;
inline constexpr int file = 17;
inline constexpr int enumMember = 20;
inline constexpr int structKind = 22;
inline constexpr int event = 23;
inline constexpr int typeParameter = 25;
}  // namespace itemkind

// How items sort: names in scope first, then labels and fields, members,
// globals, builtin words, and keywords last
enum class Rank { Local, Label, Member, Global, Builtin, Keyword };

// One offered word. A replaced span, in bytes of the buffer, is set when
// choosing the item rewrites more than the word typed, Sum.Variant into
// Variant for instance
struct Item {
    std::string label;
    int kind;
    std::string detail;
    std::string doc;
    Rank rank;
    std::optional<std::int64_t> replaceLo;
    std::string filter;
};

using Items = std::vector<Item>;

// Where the cursor sits, as completion reads it
enum class Place {
    Quiet,
    Import,
    Member,
    Type,
    AttrType,
    AttrKey,
    AttrTarget,
    Top,
    TopHeader,
    ContractStart,
    ContractHeader,
    SubcontractStart,
    RecordBody,
    Requirements,
    Amends,
    Expression,
    ParamName,
};

// The place, the frame holding the statement, and whether the word starts
// that statement
struct Spot {
    Place place;
    int frame;
    bool isStart;
    bool isInCourse;
};

/**
 * Reads the place of a scan's cursor.
 * @params scan - the scan
 * @returns {Spot} - where the cursor sits
 */
Spot spotOf(const Scan& scan);

/**
 * The keywords and contextual words a place offers.
 * @params scan - the scan, spot - its place
 * @returns {Items} - one keyword item per word
 */
Items keywordItems(const Scan& scan, const Spot& spot);

/**
 * The builtin types, the composites first, as type items.
 * @returns {Items} - one item per builtin type
 */
Items builtinTypeItems();

/**
 * The builtin words a body reads: the callees, the constructors, Unit, and
 * now inside a course.
 * @params isInCourse - whether the body is a course
 * @returns {Items} - one item per word
 */
Items builtinValueItems(bool isInCourse);

/**
 * An item for a builtin word, its line and text from the hover table.
 * @params name - the word as the table keys it, label - what the item inserts,
 * kind - the item kind, rank - its rank
 * @returns {Item} - the item
 */
Item builtinItem(std::string_view name, std::string_view label, int kind, Rank rank);

/**
 * An item for a declaration of the name index, its hover as documentation.
 * @params decl - the declaration, rank - its rank
 * @returns {Item} - the item
 */
Item declItem(const nav::Decl& decl, Rank rank);

/**
 * The hover markdown of a declaration: its line, where it sits, its comment.
 * @params decl - the declaration
 * @returns {std::string} - the markdown
 */
std::string declMarkdown(const nav::Decl& decl);

/**
 * The declaration of a kind and name in an index, the first one.
 * @params index - the index, name - the name, kinds - the kinds wanted
 * @returns {int} - its id, -1 when none
 */
int findDecl(const nav::Index& index, std::string_view name,
             std::initializer_list<nav::DeclKind> kinds);

/**
 * The declarations sitting in another, a contract's members including the
 * pledges and signals of its subcontracts, a record's fields.
 * @params index - the index, owner - the owner's id, kinds - the kinds wanted
 * @returns {std::vector<int>} - their ids in declaration order
 */
std::vector<int> membersOf(const nav::Index& index, int owner,
                           std::initializer_list<nav::DeclKind> kinds);

/**
 * Adds an item per declaration of the given kinds sitting in nothing: the
 * records, sums, contracts, and the like, the variants and schemas among
 * them since their names are global.
 * @params items - the list, index - the index, kinds - the kinds wanted
 */
void addGlobals(Items& items, const nav::Index& index, std::initializer_list<nav::DeclKind> kinds);

/**
 * Adds an item per member of a named contract or record.
 * @params items - the list, index - the index, owner - the owner's name, ownerKinds - what the
 * owner may be, kinds - the member kinds wanted, rank - their rank
 */
void addMembers(Items& items, const nav::Index& index, std::string_view owner,
                std::initializer_list<nav::DeclKind> ownerKinds,
                std::initializer_list<nav::DeclKind> kinds, Rank rank);

/**
 * The completion list a client reads: the items deduplicated by label, the
 * earlier rank winning, sorted by rank then label.
 * @params items - the items, text - the buffer, cursor - the cursor, encoding - the agreed unit
 * @returns {json::Value} - the CompletionList
 */
json::Value completionList(Items items, std::string_view text, std::int64_t cursor,
                           Encoding encoding);

/**
 * The module path items of an import line: the packages and modules under
 * every directory the loader searches, at the dotted path typed so far.
 * @params scan - the scan, path - the buffer's file
 * @returns {Items} - one item per directory or module
 */
Items importItems(const Scan& scan, const std::string& path);

/**
 * The names an older version records for an amends block: its vows, its
 * pledges and signals, its subcontracts, and its remedies, read from the
 * shape file geas record wrote beside the source.
 * @params path - the buffer's file, contract - the contract, version - the amended version,
 * isVowsOnly - whether only the vows are wanted, as after prior
 * @returns {Items} - one item per name, none when the shape cannot be read
 */
Items recordedItems(const std::string& path, const std::string& contract,
                    const std::string& version, bool isVowsOnly);

}  // namespace geas::lsp
