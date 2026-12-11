// What the language server needs to speak about text: file URIs to paths
// and back, and byte offsets to the line and character pairs a client
// counts in, UTF-8 bytes or UTF-16 code units, whichever the two agreed on
// at initialize. Lines break at '\n' alone, the break geas check counts
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "json.hpp"

namespace geas::lsp {

// The unit a position's character counts in
enum class Encoding { UTF8, UTF16 };

// A zero based line and a zero based character in the agreed unit
struct Position {
    std::int64_t line;
    std::int64_t character;
};

/**
 * The local path a file URI names, percent escapes decoded.
 * @params uri - the URI, file:///path or file://localhost/path
 * @returns {std::optional<std::string>} - the path, or nothing for any other URI
 */
std::optional<std::string> pathOfURI(std::string_view uri);

/**
 * A path made absolute against the working directory and normalized, the
 * form the server keys files by.
 * @params path - the path
 * @returns {std::string} - the absolute path, or the path as it was when it cannot be made so
 */
std::string absolutePath(std::string_view path);

/**
 * The file URI of a path, made absolute against the working directory, every
 * byte outside the unreserved set and '/' percent encoded.
 * @params path - the path
 * @returns {std::string} - the URI
 */
std::string uriOfPath(std::string_view path);

/**
 * The position of a byte offset, clamped into the text and back to the
 * start of the scalar it falls in.
 * @params text - the text, offset - the byte offset, encoding - the agreed unit
 * @returns {Position} - the line and character
 */
Position positionAt(std::string_view text, std::int64_t offset, Encoding encoding);

/**
 * The byte offset of a position, the inverse of positionAt. A line past the
 * last is the end of the text, a character past its line's end is that
 * end, and a character inside a scalar, the second half of a surrogate pair
 * or the middle of a multibyte sequence, rounds back to the scalar's start.
 * @params text - the text, position - the line and character, encoding - the agreed unit
 * @returns {std::int64_t} - the byte offset, always on a scalar boundary
 */
std::int64_t offsetAt(std::string_view text, Position position, Encoding encoding);

/**
 * A position as the JSON object a client reads, or nothing when the value
 * holds no integer line and character.
 * @params value - the JSON position
 * @returns {std::optional<Position>} - the position
 */
std::optional<Position> positionOf(const json::Value* value);

/**
 * A position as the JSON object a client reads.
 * @params position - the position
 * @returns {json::Value} - the object with line and character
 */
json::Value positionJSON(Position position);

/**
 * The range over a byte span as the JSON object a client reads.
 * @params text - the text, lo - the first byte, hi - one past the last, encoding - the agreed unit
 * @returns {json::Value} - the object with start and end
 */
json::Value rangeJSON(std::string_view text, std::int64_t lo, std::int64_t hi, Encoding encoding);

}  // namespace geas::lsp
