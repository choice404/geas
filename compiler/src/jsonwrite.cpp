// The JSON writer, the value builders, and the path readers, see json.hpp
#include <charconv>
#include <cmath>

#include "json.hpp"

namespace geas::json {

namespace {

// Past this a double no longer holds every integer, so it prints as a float
constexpr double exactIntegerLimit = 9007199254740992.0;
constexpr int controlLimit = 0x20;
constexpr std::string_view hexDigits = "0123456789abcdef";

void writeString(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out.append("\\n");
        } else if (c == '\r') {
            out.append("\\r");
        } else if (c == '\t') {
            out.append("\\t");
        } else if (byte < controlLimit) {
            out.append("\\u00");
            out.push_back(hexDigits[byte >> 4]);
            out.push_back(hexDigits[byte & 0xF]);
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
}

void writeNumber(std::string& out, double number) {
    if (!std::isfinite(number)) {
        out.append("null");
        return;
    }
    char buffer[32];
    const bool isExact = number == std::trunc(number) && std::fabs(number) < exactIntegerLimit;
    const auto [end, error] =
        isExact ? std::to_chars(buffer, buffer + sizeof buffer, static_cast<std::int64_t>(number))
                : std::to_chars(buffer, buffer + sizeof buffer, number);
    if (error != std::errc{}) {
        out.append("null");
        return;
    }
    out.append(buffer, end);
}

void writeValue(std::string& out, const Value& value);

void writeContainer(std::string& out, const Value& value) {
    const bool isObject = value.kind == Kind::Object;
    out.push_back(isObject ? '{' : '[');
    for (std::size_t i = 0; i < value.items.size(); ++i) {
        if (i > 0) {
            out.push_back(',');
        }
        if (isObject) {
            writeString(out, value.keys[i]);
            out.push_back(':');
        }
        writeValue(out, value.items[i]);
    }
    out.push_back(isObject ? '}' : ']');
}

void writeValue(std::string& out, const Value& value) {
    switch (value.kind) {
        case Kind::Null: out.append("null"); return;
        case Kind::Bool: out.append(value.boolean ? "true" : "false"); return;
        case Kind::Number: writeNumber(out, value.number); return;
        case Kind::String: writeString(out, value.text); return;
        case Kind::Array:
        case Kind::Object: writeContainer(out, value); return;
    }
}

// A container laid out one member a line, each level two spaces deeper;
// an empty one stays on its line
void writeIndentedValue(std::string& out, const Value& value, int depth) {
    const bool isContainer = value.kind == Kind::Array || value.kind == Kind::Object;
    if (!isContainer || value.items.empty()) {
        writeValue(out, value);
        return;
    }
    const bool isObject = value.kind == Kind::Object;
    const std::string inner(static_cast<std::size_t>(depth + 1) * 2, ' ');
    out.push_back(isObject ? '{' : '[');
    for (std::size_t i = 0; i < value.items.size(); ++i) {
        out.append(i > 0 ? ",\n" : "\n").append(inner);
        if (isObject) {
            writeString(out, value.keys[i]);
            out.append(": ");
        }
        writeIndentedValue(out, value.items[i], depth + 1);
    }
    out.append("\n").append(static_cast<std::size_t>(depth) * 2, ' ');
    out.push_back(isObject ? '}' : ']');
}

}  // namespace

std::string writeIndented(const Value& value) {
    std::string out;
    writeIndentedValue(out, value, 0);
    return out;
}

const Value* Value::find(std::string_view key) const {
    if (kind != Kind::Object) {
        return nullptr;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] == key) {
            return &items[i];
        }
    }
    return nullptr;
}

Value& Value::set(std::string_view key, Value value) {
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] == key) {
            items[i] = std::move(value);
            return *this;
        }
    }
    keys.emplace_back(key);
    items.push_back(std::move(value));
    return *this;
}

Value makeNull() {
    return Value{};
}

Value makeBool(bool value) {
    Value result;
    result.kind = Kind::Bool;
    result.boolean = value;
    return result;
}

Value makeNumber(double value) {
    Value result;
    result.kind = Kind::Number;
    result.number = value;
    return result;
}

Value makeString(std::string_view value) {
    Value result;
    result.kind = Kind::String;
    result.text = std::string{value};
    return result;
}

Value makeArray(std::vector<Value> items) {
    Value result;
    result.kind = Kind::Array;
    result.items = std::move(items);
    return result;
}

Value makeObject(std::initializer_list<std::pair<std::string_view, Value>> members) {
    Value result;
    result.kind = Kind::Object;
    for (const auto& [key, value] : members) {
        result.set(key, value);
    }
    return result;
}

std::string write(const Value& value) {
    std::string out;
    writeValue(out, value);
    return out;
}

const Value* valueAt(const Value& value, std::initializer_list<std::string_view> path) {
    const Value* cursor = &value;
    for (const std::string_view key : path) {
        cursor = cursor->find(key);
        if (cursor == nullptr) {
            return nullptr;
        }
    }
    return cursor;
}

std::optional<std::string_view> stringAt(const Value& value,
                                         std::initializer_list<std::string_view> path) {
    const Value* found = valueAt(value, path);
    if (found == nullptr || found->kind != Kind::String) {
        return std::nullopt;
    }
    return std::string_view{found->text};
}

std::optional<std::int64_t> integerAt(const Value& value,
                                      std::initializer_list<std::string_view> path) {
    const Value* found = valueAt(value, path);
    if (found == nullptr || found->kind != Kind::Number) {
        return std::nullopt;
    }
    const double number = found->number;
    if (number != std::trunc(number) || std::fabs(number) >= exactIntegerLimit) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(number);
}

}  // namespace geas::json
