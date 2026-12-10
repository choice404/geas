// The language server's framing, see lsptransport.hpp
#include "lsptransport.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>

namespace geas::lsp {

namespace {

constexpr std::size_t maxHeaderLine = 8 * 1024;
constexpr std::size_t maxHeaderLines = 64;
constexpr std::size_t discardChunk = 64 * 1024;
constexpr std::string_view lengthHeader = "content-length";

// One header line without its line end, or why none came
std::expected<std::string, FrameError> readLine(std::FILE* in, bool isFirst) {
    std::string line;
    while (true) {
        const int c = std::getc(in);
        if (c == EOF) {
            const bool isClean = isFirst && line.empty();
            return std::unexpected(isClean ? FrameError::EndOfInput : FrameError::Truncated);
        }
        if (c == '\n') {
            break;
        }
        if (line.size() >= maxHeaderLine) {
            return std::unexpected(FrameError::HeaderTooLong);
        }
        line.push_back(static_cast<char>(c));
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

bool equalsIgnoringCase(std::string_view left, std::string_view right) {
    return std::ranges::equal(left, right, [](char a, char b) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
        return lower(a) == lower(b);
    });
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

// The Content-Length a header line carries, nothing for another header,
// and an error for a length that is not a plain decimal count
std::expected<std::optional<std::uint64_t>, FrameError> lengthOf(std::string_view line) {
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos ||
        !equalsIgnoringCase(trimmed(line.substr(0, colon)), lengthHeader)) {
        return std::nullopt;
    }
    const std::string_view digits = trimmed(line.substr(colon + 1));
    std::uint64_t length = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), length);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size()) {
        return std::unexpected(FrameError::BadLength);
    }
    return length;
}

// Reads the header block up to its blank line, the length it named if any
std::expected<std::optional<std::uint64_t>, FrameError> readHeaders(std::FILE* in) {
    std::optional<std::uint64_t> length;
    bool isBad = false;
    for (std::size_t count = 0; count <= maxHeaderLines; ++count) {
        auto line = readLine(in, count == 0);
        if (!line) {
            return std::unexpected(line.error());
        }
        if (line->empty()) {
            return isBad ? std::unexpected(FrameError::BadLength)
                         : std::expected<std::optional<std::uint64_t>, FrameError>{length};
        }
        auto found = lengthOf(*line);
        isBad = isBad || !found;
        if (found && found->has_value()) {
            length = **found;
        }
    }
    return std::unexpected(FrameError::HeaderTooLong);
}

}  // namespace

bool skipBody(std::FILE* in, std::uint64_t length) {
    std::array<char, discardChunk> chunk{};
    while (length > 0) {
        const std::size_t want = std::min<std::uint64_t>(length, chunk.size());
        if (std::fread(chunk.data(), 1, want, in) != want) {
            return false;
        }
        length -= want;
    }
    return true;
}

std::expected<std::string, FrameError> readMessage(std::FILE* in, std::uint64_t& oversized) {
    const auto headers = readHeaders(in);
    if (!headers) {
        return std::unexpected(headers.error());
    }
    if (!headers->has_value()) {
        return std::unexpected(FrameError::NoLength);
    }
    const std::uint64_t length = **headers;
    if (length > maxBodyBytes) {
        oversized = length;
        return std::unexpected(FrameError::TooLarge);
    }
    std::string body(static_cast<std::size_t>(length), '\0');
    if (std::fread(body.data(), 1, body.size(), in) != body.size()) {
        return std::unexpected(FrameError::Truncated);
    }
    return body;
}

bool writeMessage(std::FILE* out, std::string_view body) {
    const std::string header = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    const bool isHeaderWritten = std::fwrite(header.data(), 1, header.size(), out) == header.size();
    const bool isBodyWritten = std::fwrite(body.data(), 1, body.size(), out) == body.size();
    return std::fflush(out) == 0 && isHeaderWritten && isBodyWritten;
}

bool isRecoverable(FrameError error) {
    return error == FrameError::NoLength || error == FrameError::BadLength ||
           error == FrameError::TooLarge;
}

std::string_view frameErrorMessage(FrameError error) {
    switch (error) {
        case FrameError::EndOfInput: return "the input ended";
        case FrameError::Truncated: return "the input ended inside a message";
        case FrameError::HeaderTooLong: return "a header line or block is too long";
        case FrameError::NoLength: return "a message has no Content-Length header";
        case FrameError::BadLength: return "a Content-Length is not a decimal byte count";
        case FrameError::TooLarge: return "a message body is larger than the server reads";
    }
    return "the frame is malformed";
}

}  // namespace geas::lsp
