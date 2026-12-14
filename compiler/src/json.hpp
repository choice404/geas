// A small JSON reader and writer for the language server. A value is one
// tagged struct: null, a Bool, a number held as a double, a string, an
// array, or an object whose keys keep the order they were read or set in,
// so what the server writes is the same bytes every run. The reader holds
// to RFC 8259: every escape, \uXXXX with its surrogate pairs, strings that
// must be valid UTF-8, a nesting limit, and nothing but whitespace after the
// value. Bad input comes back as an error, never a crash
#pragma once

#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace geas::json {

// The deepest an array or object may nest before the reader refuses it
inline constexpr int maxDepth = 128;

enum class Kind { Null, Bool, Number, String, Array, Object };

// One JSON value. An array keeps its elements in items; an object keeps its
// keys in keys and the value of each in items at the same index
struct Value {
    Kind kind = Kind::Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<std::string> keys;
    std::vector<Value> items;

    /**
     * The member of an object under key.
     * @params key - the member name
     * @returns {const Value*} - the member, or null when this is no object or has no such key
     */
    const Value* find(std::string_view key) const;

    /**
     * Sets a member of an object, replacing one already under the key.
     * @params key - the member name, value - its value
     * @returns {Value&} - this object, so sets chain
     */
    Value& set(std::string_view key, Value value);
};

Value makeNull();
Value makeBool(bool value);
Value makeNumber(double value);
Value makeString(std::string_view value);
Value makeArray(std::vector<Value> items = {});
Value makeObject(std::initializer_list<std::pair<std::string_view, Value>> members = {});

/**
 * Parses one JSON text.
 * @params text - the whole text
 * @returns {std::expected<Value, std::string>} - the value, or why the text is not JSON
 */
std::expected<Value, std::string> parse(std::string_view text);

/**
 * Writes a value as compact JSON, non ASCII text as raw UTF-8.
 * @params value - the value to write
 * @returns {std::string} - the JSON text
 */
std::string write(const Value& value);

/**
 * Writes a value as JSON laid out for reading, one member a line and two
 * spaces a level, non ASCII text as raw UTF-8.
 * @params value - the value to write
 * @returns {std::string} - the JSON text, no trailing newline
 */
std::string writeIndented(const Value& value);

/**
 * The string under a chain of object keys.
 * @params value - the root, path - the keys to walk
 * @returns {std::optional<std::string_view>} - the string, or nothing when a step is missing
 */
std::optional<std::string_view> stringAt(const Value& value,
                                         std::initializer_list<std::string_view> path);

/**
 * The integer under a chain of object keys, a number with no fraction.
 * @params value - the root, path - the keys to walk
 * @returns {std::optional<std::int64_t>} - the integer, or nothing when a step is missing
 */
std::optional<std::int64_t> integerAt(const Value& value,
                                      std::initializer_list<std::string_view> path);

/**
 * The value under a chain of object keys.
 * @params value - the root, path - the keys to walk
 * @returns {const Value*} - the value, or null when a step is missing
 */
const Value* valueAt(const Value& value, std::initializer_list<std::string_view> path);

}  // namespace geas::json
