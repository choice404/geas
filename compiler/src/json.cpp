// The JSON reader, see json.hpp
#include "json.hpp"

#include <charconv>

#include "utf8.hpp"

namespace geas::json {

namespace {

constexpr std::int64_t highSurrogateLo = 0xD800;
constexpr std::int64_t lowSurrogateLo = 0xDC00;
constexpr std::int64_t surrogateHi = 0xE000;
constexpr std::int64_t surrogateBase = 0x10000;
constexpr int surrogateShift = 10;
constexpr int controlLimit = 0x20;

using Result = std::expected<Value, std::string>;

// Appends a scalar as UTF-8
void appendScalar(std::string& out, std::int64_t scalar) {
    if (scalar < 0x80) {
        out.push_back(static_cast<char>(scalar));
    } else if (scalar < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (scalar >> 6)));
        out.push_back(static_cast<char>(0x80 | (scalar & 0x3F)));
    } else if (scalar < surrogateBase) {
        out.push_back(static_cast<char>(0xE0 | (scalar >> 12)));
        out.push_back(static_cast<char>(0x80 | ((scalar >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (scalar & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (scalar >> 18)));
        out.push_back(static_cast<char>(0x80 | ((scalar >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((scalar >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (scalar & 0x3F)));
    }
}

class Reader {
public:
    explicit Reader(std::string_view text) : text_{text} {}

    Result run();

private:
    Result value();
    Result array();
    Result object();
    Result literal(std::string_view word, Value result);
    Result numberValue();
    bool scanNumber();
    std::size_t digits();
    std::expected<std::string, std::string> stringBody();
    std::expected<std::int64_t, std::string> hexQuad();
    std::expected<std::int64_t, std::string> escapedScalar();
    std::expected<void, std::string> escape(std::string& out);
    void skipSpace();
    int peek() const { return byteAt(text_, static_cast<std::int64_t>(pos_)); }
    bool eat(char c);
    std::unexpected<std::string> fail(std::string_view what) const;

    std::string_view text_;
    std::size_t pos_ = 0;
    int depth_ = 0;
};

std::unexpected<std::string> Reader::fail(std::string_view what) const {
    return std::unexpected("JSON " + std::string{what} + " at byte " + std::to_string(pos_));
}

void Reader::skipSpace() {
    while (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r') {
        ++pos_;
    }
}

bool Reader::eat(char c) {
    skipSpace();
    if (peek() != c) {
        return false;
    }
    ++pos_;
    return true;
}

Result Reader::run() {
    Result result = value();
    if (!result) {
        return result;
    }
    skipSpace();
    if (pos_ != text_.size()) {
        return fail("has text after the value");
    }
    return result;
}

Result Reader::value() {
    skipSpace();
    switch (peek()) {
        case '{': return object();
        case '[': return array();
        case 't': return literal("true", makeBool(true));
        case 'f': return literal("false", makeBool(false));
        case 'n': return literal("null", makeNull());
        case '"': {
            auto body = stringBody();
            if (!body) {
                return std::unexpected(body.error());
            }
            return makeString(*body);
        }
        default: return numberValue();
    }
}

Result Reader::literal(std::string_view word, Value result) {
    if (text_.substr(pos_, word.size()) != word) {
        return fail("has an unknown word");
    }
    pos_ += word.size();
    return result;
}

Result Reader::array() {
    if (++depth_ > maxDepth) {
        return fail("nests too deep");
    }
    ++pos_;
    Value result = makeArray();
    if (eat(']')) {
        --depth_;
        return result;
    }
    do {
        Result item = value();
        if (!item) {
            return item;
        }
        result.items.push_back(std::move(*item));
    } while (eat(','));
    if (!eat(']')) {
        return fail("array is not closed");
    }
    --depth_;
    return result;
}

Result Reader::object() {
    if (++depth_ > maxDepth) {
        return fail("nests too deep");
    }
    ++pos_;
    Value result = makeObject();
    if (eat('}')) {
        --depth_;
        return result;
    }
    do {
        skipSpace();
        if (peek() != '"') {
            return fail("object key is not a string");
        }
        auto key = stringBody();
        if (!key) {
            return std::unexpected(key.error());
        }
        if (!eat(':')) {
            return fail("object key has no ':'");
        }
        Result item = value();
        if (!item) {
            return item;
        }
        result.set(*key, std::move(*item));
    } while (eat(','));
    if (!eat('}')) {
        return fail("object is not closed");
    }
    --depth_;
    return result;
}

std::size_t Reader::digits() {
    const std::size_t from = pos_;
    while (peek() >= '0' && peek() <= '9') {
        ++pos_;
    }
    return pos_ - from;
}

// Steps over a number in the RFC grammar, false when it breaks it, since
// from_chars takes forms JSON does not
bool Reader::scanNumber() {
    if (peek() == '-') {
        ++pos_;
    }
    const bool isLeadZero = peek() == '0';
    const std::size_t whole = digits();
    if (whole == 0 || (isLeadZero && whole > 1)) {
        return false;
    }
    const bool hasFraction = peek() == '.';
    pos_ += hasFraction ? 1 : 0;
    if (hasFraction && digits() == 0) {
        return false;
    }
    if (peek() != 'e' && peek() != 'E') {
        return true;
    }
    ++pos_;
    if (peek() == '+' || peek() == '-') {
        ++pos_;
    }
    return digits() > 0;
}

Result Reader::numberValue() {
    const std::size_t start = pos_;
    if (!scanNumber()) {
        return fail("has a malformed number");
    }
    double parsed = 0;
    const auto [end, error] = std::from_chars(text_.data() + start, text_.data() + pos_, parsed);
    if (error != std::errc{} || end != text_.data() + pos_) {
        return fail("has a number out of range");
    }
    return makeNumber(parsed);
}

std::expected<std::int64_t, std::string> Reader::hexQuad() {
    std::int64_t scalar = 0;
    for (int i = 0; i < 4; ++i) {
        if (!isHexDigit(peek())) {
            return fail("has a malformed \\u escape");
        }
        scalar = scalar * 16 + hexValue(peek());
        ++pos_;
    }
    return scalar;
}

// The scalar of a \u escape, its pair read when it is a high surrogate
std::expected<std::int64_t, std::string> Reader::escapedScalar() {
    auto first = hexQuad();
    if (!first || *first < highSurrogateLo || *first >= surrogateHi) {
        return first;
    }
    if (*first >= lowSurrogateLo) {
        return fail("has a lone low surrogate");
    }
    if (text_.substr(pos_, 2) != "\\u") {
        return fail("has a lone high surrogate");
    }
    pos_ += 2;
    auto second = hexQuad();
    if (!second) {
        return second;
    }
    if (*second < lowSurrogateLo || *second >= surrogateHi) {
        return fail("has a high surrogate with no low one");
    }
    return surrogateBase + ((*first - highSurrogateLo) << surrogateShift) +
           (*second - lowSurrogateLo);
}

std::expected<void, std::string> Reader::escape(std::string& out) {
    const int c = peek();
    ++pos_;
    switch (c) {
        case '"': out.push_back('"'); return {};
        case '\\': out.push_back('\\'); return {};
        case '/': out.push_back('/'); return {};
        case 'b': out.push_back('\b'); return {};
        case 'f': out.push_back('\f'); return {};
        case 'n': out.push_back('\n'); return {};
        case 'r': out.push_back('\r'); return {};
        case 't': out.push_back('\t'); return {};
        case 'u': break;
        default: return fail("has an unknown escape");
    }
    auto scalar = escapedScalar();
    if (!scalar) {
        return std::unexpected(scalar.error());
    }
    appendScalar(out, *scalar);
    return {};
}

std::expected<std::string, std::string> Reader::stringBody() {
    ++pos_;
    std::string out;
    while (peek() != '"') {
        const int c = peek();
        if (c == endOfInput) {
            return fail("string is not closed");
        }
        if (c < controlLimit) {
            return fail("string holds a raw control character");
        }
        ++pos_;
        if (c != '\\') {
            out.push_back(static_cast<char>(c));
            continue;
        }
        auto escaped = escape(out);
        if (!escaped) {
            return std::unexpected(escaped.error());
        }
    }
    ++pos_;
    if (!isValidUTF8(out)) {
        return fail("string is not valid UTF-8");
    }
    return out;
}

}  // namespace

std::expected<Value, std::string> parse(std::string_view text) {
    return Reader{text}.run();
}

}  // namespace geas::json
