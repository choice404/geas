// The bytes of a string literal. The parser keeps a string body in one
// canonical spelling, printable ASCII raw, backslash and quote escaped, and
// everything else as \u{hex}; decoding it gives the raw UTF-8 bytes of the
// value, which is what both the body lowering and the constant tables carry
#pragma once

#include <string>
#include <string_view>

namespace geas {

/**
 * Decodes a canonical string body to the bytes of its value.
 * @params body - the body the parser kept
 * @returns {std::string} - the raw UTF-8 bytes
 */
std::string decodeStringBody(std::string_view body);

}  // namespace geas
