// Decoding a canonical string body, see strbody.hpp
#include "strbody.hpp"

#include <cstdint>

#include "utf8.hpp"

namespace geas {

namespace {

constexpr int hexBase = 16;

// The marker bits of the UTF-8 lead and continuation bytes
constexpr std::int64_t twoByteLimit = 0x800;
constexpr std::int64_t threeByteLimit = 0x10000;
constexpr int continuationBits = 6;
constexpr std::int64_t continuationMask = 0x3F;
constexpr std::int64_t continuationLead = 0x80;
constexpr std::int64_t twoByteLead = 0xC0;
constexpr std::int64_t threeByteLead = 0xE0;
constexpr std::int64_t fourByteLead = 0xF0;
constexpr std::int64_t asciiLimit = 0x80;

// Appends the continuation bytes of a scalar, count of them, high bits first
void pushContinuations(std::string& out, std::int64_t scalar, int count) {
    for (int i = count - 1; i >= 0; --i) {
        const std::int64_t bits = (scalar >> (continuationBits * i)) & continuationMask;
        out.push_back(static_cast<char>(continuationLead + bits));
    }
}

// Appends the UTF-8 bytes of one scalar
void pushUTF8(std::string& out, std::int64_t scalar) {
    if (scalar < asciiLimit) {
        out.push_back(static_cast<char>(scalar));
        return;
    }
    const int count = scalar < twoByteLimit ? 1 : scalar < threeByteLimit ? 2 : 3;
    const std::int64_t lead = count == 1 ? twoByteLead : count == 2 ? threeByteLead : fourByteLead;
    out.push_back(static_cast<char>(lead + (scalar >> (continuationBits * count))));
    pushContinuations(out, scalar, count);
}

// Decodes a \u{hex} escape whose brace sits at pos, appending the scalar as
// UTF-8 and returning the offset of the closing brace
std::size_t decodeUnicode(std::string_view body, std::size_t pos, std::string& out) {
    std::int64_t scalar = 0;
    std::size_t cursor = pos + 1;
    while (cursor < body.size() && body[cursor] != '}') {
        scalar = scalar * hexBase + hexValue(byteAt(body, static_cast<std::int64_t>(cursor)));
        ++cursor;
    }
    pushUTF8(out, scalar);
    return cursor;
}

}  // namespace

// Printable ASCII raw, backslash and quote escaped, everything else as
// \u{hex}, decoded to the raw UTF-8 bytes of the value
std::string decodeStringBody(std::string_view body) {
    std::string out;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '\\' || i + 1 >= body.size()) {
            out.push_back(body[i]);
            continue;
        }
        ++i;
        switch (body[i]) {
            case 'u': i = decodeUnicode(body, i + 1, out); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            case '0': out.push_back('\0'); break;
            default: out.push_back(body[i]); break;
        }
    }
    return out;
}

}  // namespace geas
