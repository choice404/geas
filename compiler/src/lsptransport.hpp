// The language server's framing on standard input and output: a block of
// header lines, a blank line, then exactly Content-Length bytes of JSON.
// The reader bounds every part, a header line, the header block, and a
// body, so input that is malformed, truncated, or claims a body past the
// limit comes back as an error and never as a crash or an unbounded read
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <string>
#include <string_view>

namespace geas::lsp {

// The largest body the server reads; a larger one is skipped unread once
// the caller has answered it
inline constexpr std::size_t maxBodyBytes = std::size_t{64} * 1024 * 1024;

// Why no message came: the input ended, or the frame was malformed. The
// stream goes on after NoLength, BadLength, and TooLarge, whose frame was
// stepped over, and ends after the others
enum class FrameError {
    EndOfInput,
    Truncated,
    HeaderTooLong,
    NoLength,
    BadLength,
    TooLarge,
};

/**
 * Reads one framed message body. A body past maxBodyBytes is left unread,
 * its length in oversized, for skipBody to step over.
 * @params in - the stream to read from, oversized - set to the length of a body left unread
 * @returns {std::expected<std::string, FrameError>} - the body, or why there is none
 */
std::expected<std::string, FrameError> readMessage(std::FILE* in, std::uint64_t& oversized);

/**
 * Steps over a body readMessage left unread, a chunk at a time.
 * @params in - the stream, length - the bytes to step over
 * @returns {bool} - whether the input held them all
 */
bool skipBody(std::FILE* in, std::uint64_t length);

/**
 * Writes one framed message and flushes it.
 * @params out - the stream to write to, body - the JSON text
 * @returns {bool} - whether every byte was written
 */
bool writeMessage(std::FILE* out, std::string_view body);

/**
 * Whether the stream can still be read after the error.
 * @params error - the framing error
 * @returns {bool} - true when the frame was stepped over and the next can be read
 */
bool isRecoverable(FrameError error);

/**
 * A plain description of a framing error, for the error reply and the log.
 * @params error - the framing error
 * @returns {std::string_view} - a static description
 */
std::string_view frameErrorMessage(FrameError error);

}  // namespace geas::lsp
