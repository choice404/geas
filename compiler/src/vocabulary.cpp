// The dump-keywords listing, see vocabulary.hpp
#include "vocabulary.hpp"

#include <span>
#include <vector>

#include "token.hpp"

namespace geas {

namespace {

// The contextual words, each a plain identifier outside the position it opens
constexpr std::array contextualWords{
    word::fulfill, word::partial, word::every,   word::backoff,   word::cap,
    word::on,      word::as,      word::timeout, word::rename,    word::retire,
    word::latch,   word::restart, word::prior,   word::fulfilled, word::pending,
    word::broken,  word::attribute, word::branch,
};

// The builtin contract methods, break aside since it is a hard keyword
constexpr std::array methodWords{word::sign, word::resume, word::status, word::park,
                                 word::partial};

// The builtins in callee position
constexpr std::array builtinWords{word::len, word::bytes, word::text, word::byteList, word::now};

constexpr std::array constructorWords{word::some, word::ok, word::err, word::none};

constexpr std::array attributeWords{word::version, word::term, word::abi, word::symbol};

void appendLines(std::string& out, std::span<const std::string_view> words) {
    for (const std::string_view spelling : words) {
        out.append(spelling);
        out.push_back('\n');
    }
}

void appendSection(std::string& out, std::string_view name,
                   std::span<const std::string_view> words) {
    out.append("# ");
    out.append(name);
    out.push_back('\n');
    appendLines(out, words);
}

// The type section: the scalars, the composites, then StoreError
std::vector<std::string_view> typeWords() {
    std::vector<std::string_view> names;
    for (const auto& [spelling, kind] : builtinScalars) {
        names.push_back(spelling);
    }
    names.insert(names.end(), builtinComposites.begin(), builtinComposites.end());
    names.push_back(word::storeError);
    return names;
}

}  // namespace

std::string vocabularyListing() {
    std::string out;
    appendLines(out, keywordSpellings());
    appendSection(out, "contextual", contextualWords);
    appendSection(out, "method", methodWords);
    appendSection(out, "builtin", builtinWords);
    appendSection(out, "type", typeWords());
    appendSection(out, "constructor", constructorWords);
    appendSection(out, "attribute", attributeWords);
    return out;
}

}  // namespace geas
