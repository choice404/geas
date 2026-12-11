// URIs and positions, see lsptext.hpp
#include "lsptext.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

#include "utf8.hpp"

namespace geas::lsp {

namespace {

constexpr std::string_view fileScheme = "file://";
constexpr std::string_view localHost = "localhost";
constexpr std::string_view upperHex = "0123456789ABCDEF";
constexpr int continuationLo = 0x80;
constexpr int continuationHi = 0xC0;
constexpr int astralLead = 0xF0;

bool isUnreserved(unsigned char c) {
    const bool isAlpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    const bool isDigit = c >= '0' && c <= '9';
    return isAlpha || isDigit || c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
}

// Decodes every %XX in a URI path, nothing for a malformed escape or a NUL
std::optional<std::string> percentDecoded(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            out.push_back(text[i]);
            continue;
        }
        const bool isWhole = i + 2 < text.size();
        const int high = isWhole ? hexValue(static_cast<unsigned char>(text[i + 1])) : -1;
        const int low = isWhole ? hexValue(static_cast<unsigned char>(text[i + 2])) : -1;
        if (high < 0 || low < 0 || (high == 0 && low == 0)) {
            return std::nullopt;
        }
        out.push_back(static_cast<char>(high * 16 + low));
        i += 2;
    }
    return out;
}

bool isContinuation(std::string_view text, std::int64_t offset) {
    const int byte = byteAt(text, offset);
    return byte >= continuationLo && byte < continuationHi;
}

}  // namespace

std::optional<std::string> pathOfURI(std::string_view uri) {
    if (uri.substr(0, fileScheme.size()) != fileScheme) {
        return std::nullopt;
    }
    std::string_view rest = uri.substr(fileScheme.size());
    if (rest.substr(0, localHost.size()) == localHost) {
        rest.remove_prefix(localHost.size());
    }
    if (rest.empty() || rest.front() != '/') {
        return std::nullopt;
    }
    rest = rest.substr(0, rest.find_first_of("?#"));
    return percentDecoded(rest);
}

std::string absolutePath(std::string_view path) {
    std::error_code error;
    const std::filesystem::path absolute =
        std::filesystem::absolute(std::filesystem::path{path}, error);
    return error ? std::string{path} : absolute.lexically_normal().generic_string();
}

std::string uriOfPath(std::string_view path) {
    const std::string full = absolutePath(path);
    std::string uri{fileScheme};
    for (const char c : full) {
        const auto byte = static_cast<unsigned char>(c);
        if (isUnreserved(byte)) {
            uri.push_back(c);
            continue;
        }
        uri.push_back('%');
        uri.push_back(upperHex[byte >> 4]);
        uri.push_back(upperHex[byte & 0xF]);
    }
    return uri;
}

Position positionAt(std::string_view text, std::int64_t offset, Encoding encoding) {
    const auto size = static_cast<std::int64_t>(text.size());
    std::int64_t cursor = std::clamp<std::int64_t>(offset, 0, size);
    while (cursor > 0 && isContinuation(text, cursor)) {
        --cursor;
    }
    const auto end = static_cast<std::size_t>(cursor);
    const std::size_t lineBreak = text.substr(0, end).rfind('\n');
    const std::size_t lineStart = lineBreak == std::string_view::npos ? 0 : lineBreak + 1;
    const auto line = std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(end),
                                 '\n');
    std::int64_t character = 0;
    for (std::size_t i = lineStart; i < end; ++i) {
        const int byte = byteAt(text, static_cast<std::int64_t>(i));
        if (encoding == Encoding::UTF8) {
            ++character;
        } else if (byte < continuationLo || byte >= continuationHi) {
            character += byte >= astralLead ? 2 : 1;
        }
    }
    return Position{static_cast<std::int64_t>(line), character};
}

std::int64_t offsetAt(std::string_view text, Position position, Encoding encoding) {
    const auto size = static_cast<std::int64_t>(text.size());
    std::int64_t cursor = 0;
    for (std::int64_t line = 0; line < position.line; ++line) {
        const std::size_t lineBreak = text.find('\n', static_cast<std::size_t>(cursor));
        if (lineBreak == std::string_view::npos) {
            return size;
        }
        cursor = static_cast<std::int64_t>(lineBreak) + 1;
    }
    std::int64_t units = 0;
    while (cursor < size && byteAt(text, cursor) != '\n') {
        const int lead = byteAt(text, cursor);
        const std::int64_t length = std::max<std::int64_t>(utf8SequenceLength(lead), 1);
        const std::int64_t width = encoding == Encoding::UTF8 ? length : lead >= astralLead ? 2 : 1;
        if (units + width > position.character) {
            break;
        }
        units += width;
        cursor = std::min(cursor + length, size);
    }
    return cursor;
}

std::optional<Position> positionOf(const json::Value* value) {
    if (value == nullptr) {
        return std::nullopt;
    }
    const auto line = json::integerAt(*value, {"line"});
    const auto character = json::integerAt(*value, {"character"});
    if (!line || !character) {
        return std::nullopt;
    }
    return Position{*line, *character};
}

json::Value positionJSON(Position position) {
    return json::makeObject({
        {"line", json::makeNumber(static_cast<double>(position.line))},
        {"character", json::makeNumber(static_cast<double>(position.character))},
    });
}

json::Value rangeJSON(std::string_view text, std::int64_t lo, std::int64_t hi, Encoding encoding) {
    const std::int64_t end = std::max(hi, lo);
    return json::makeObject({
        {"start", positionJSON(positionAt(text, lo, encoding))},
        {"end", positionJSON(positionAt(text, end, encoding))},
    });
}

}  // namespace geas::lsp
