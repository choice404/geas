// The content changes of a didChange, a whole text or a range replaced,
// applied in the order the client sent them, see lspserver.hpp
#include <algorithm>

#include "lspserver.hpp"

namespace geas::lsp {

namespace {

// Replaces one range of the text, both ends clamped onto it and put in order
bool applyRange(std::string& text, const json::Value& change, std::string_view replacement,
                Encoding encoding) {
    const auto start = positionOf(json::valueAt(change, {"range", "start"}));
    const auto end = positionOf(json::valueAt(change, {"range", "end"}));
    if (!start || !end) {
        return false;
    }
    const std::int64_t from = offsetAt(text, *start, encoding);
    const std::int64_t to = offsetAt(text, *end, encoding);
    const auto lo = static_cast<std::size_t>(std::min(from, to));
    const auto hi = static_cast<std::size_t>(std::max(from, to));
    text.replace(lo, hi - lo, replacement);
    return true;
}

}  // namespace

bool applyChanges(std::string& text, const json::Value& changes, Encoding encoding) {
    for (const json::Value& change : changes.items) {
        const auto replacement = json::stringAt(change, {"text"});
        if (!replacement) {
            return false;
        }
        if (change.find("range") == nullptr) {
            text = std::string{*replacement};
            continue;
        }
        if (!applyRange(text, change, *replacement, encoding)) {
            return false;
        }
    }
    return true;
}

}  // namespace geas::lsp
