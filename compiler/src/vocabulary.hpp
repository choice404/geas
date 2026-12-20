// The words of the language beyond its hard keywords: the contextual words
// the parser reads by spelling, the builtin contract methods and callees,
// the builtin type names, and the constructors Some, Ok, Err, and None.
// The parser, the checker, and the formatter compare against these, and
// dump-keywords lists them beside the lexer's keyword table, so an editor's
// syntax file is held to the very words the compiler reads
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "types.hpp"

namespace geas::word {

// Requirements labels
inline constexpr std::string_view fulfill = "fulfill";
inline constexpr std::string_view partial = "partial";

// Retry options
inline constexpr std::string_view every = "every";
inline constexpr std::string_view backoff = "backoff";
inline constexpr std::string_view cap = "cap";
inline constexpr std::string_view on = "on";

// Select arms, and the latch of an amends block
inline constexpr std::string_view as = "as";
inline constexpr std::string_view timeout = "timeout";

// A lane of a together
inline constexpr std::string_view branch = "branch";

// Amends items, the parked version, and the latch states
inline constexpr std::string_view rename = "rename";
inline constexpr std::string_view retire = "retire";
inline constexpr std::string_view latch = "latch";
inline constexpr std::string_view restart = "restart";
inline constexpr std::string_view prior = "prior";
inline constexpr std::string_view fulfilled = "fulfilled";
inline constexpr std::string_view pending = "pending";
inline constexpr std::string_view broken = "broken";

// The top level attribute declaration
inline constexpr std::string_view attribute = "attribute";

// The builtin contract methods, partial among them
inline constexpr std::string_view sign = "sign";
inline constexpr std::string_view resume = "resume";
inline constexpr std::string_view status = "status";
inline constexpr std::string_view park = "park";

// The builtins in callee position
inline constexpr std::string_view len = "len";
inline constexpr std::string_view bytes = "bytes";
inline constexpr std::string_view text = "text";
inline constexpr std::string_view byteList = "byte_list";
inline constexpr std::string_view now = "now";

// The constructors of Option and Result
inline constexpr std::string_view some = "Some";
inline constexpr std::string_view ok = "Ok";
inline constexpr std::string_view err = "Err";
inline constexpr std::string_view none = "None";

// The builtin attribute keys, version and term on a contract, abi and
// symbol on a pledge or a remedy
inline constexpr std::string_view version = "version";
inline constexpr std::string_view term = "term";
inline constexpr std::string_view abi = "abi";
inline constexpr std::string_view symbol = "symbol";

// The one type name the compiler brings in without a declaration
inline constexpr std::string_view storeError = "StoreError";

}  // namespace geas::word

namespace geas {

// The builtin scalars by their surface names
inline constexpr auto builtinScalars = std::to_array<std::pair<std::string_view, TyKind>>({
    {"Int", TyKind::Int},
    {"UInt", TyKind::UInt},
    {"Float", TyKind::Float},
    {"Bool", TyKind::Bool},
    {"Byte", TyKind::Byte},
    {"Char", TyKind::Char},
    {"String", TyKind::String},
    {"Bytes", TyKind::Bytes},
    {"Unit", TyKind::Unit},
    {"Duration", TyKind::Duration},
    {"Time", TyKind::Time},
});

// The builtin composites, the only names a "<" opens type arguments after
inline constexpr std::array<std::string_view, 5> builtinComposites{
    "List", "Map", "Option", "Result", "Tuple"};

/**
 * The listing dump-keywords prints: every hard keyword the lexer reads, one
 * a line, then a section per kind of builtin word, each opened by a line
 * "# name".
 * @returns {std::string} - the whole listing, ending in a line break
 */
std::string vocabularyListing();

}  // namespace geas
