// The geas doc command, see doc.hpp. One file prints on standard output
// unless --out names a directory; several files need --out and land there
// one per source, named by its stem. A file that does not check prints the
// faults geas check prints, gets no document, and fails the run, which goes
// on to the files after it
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "doc.hpp"

namespace geas {

namespace {

constexpr int exitSuccess = 0;
constexpr int exitFailure = 1;

enum class DocFormat { Markdown, JSON };

struct DocOptions {
    std::vector<std::string> paths;
    std::optional<std::string> outDir;
    bool isStdout = false;
    std::optional<DocFormat> format;
};

void printTo(std::FILE* stream, std::string_view text) {
    std::fwrite(text.data(), 1, text.size(), stream);
    std::fputc('\n', stream);
}

int usageError(std::string_view message) {
    printTo(stderr, "geas: " + std::string{message});
    printTo(stderr, "usage: geas doc <file>... [--out DIR | --stdout] [--format md|json]");
    return exitFailure;
}

// Reads one flag and its value, or the error that stops the run
std::optional<std::string> readFlag(DocOptions& options, std::string_view flag,
                                    std::optional<std::string_view> value) {
    if (flag == "--stdout" && options.isStdout) {
        return std::string{"doc takes --stdout once"};
    }
    if (flag == "--stdout") {
        options.isStdout = true;
        return std::nullopt;
    }
    if (!value) {
        return "doc " + std::string{flag} + " needs a value";
    }
    if (flag == "--out" && options.outDir) {
        return std::string{"doc takes --out once"};
    }
    if (flag == "--out") {
        options.outDir = std::string{*value};
        return std::nullopt;
    }
    if (options.format) {
        return std::string{"doc takes --format once"};
    }
    if (*value != "md" && *value != "json") {
        return std::string{"doc --format takes md or json"};
    }
    options.format = *value == "md" ? DocFormat::Markdown : DocFormat::JSON;
    return std::nullopt;
}

std::expected<DocOptions, std::string> readOptions(std::span<char*> args) {
    DocOptions options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg{args[i]};
        const bool isValued = arg == "--out" || arg == "--format";
        if (!isValued && arg != "--stdout") {
            options.paths.emplace_back(arg);
            continue;
        }
        const bool hasValue = isValued && i + 1 < args.size();
        const auto value = hasValue ? std::optional<std::string_view>{args[i + 1]} : std::nullopt;
        i += hasValue ? 1 : 0;
        if (auto fault = readFlag(options, arg, value)) {
            return std::unexpected(std::move(*fault));
        }
    }
    return options;
}

// The usage faults the options carry, before any file is read
std::optional<std::string> optionsFault(const DocOptions& options) {
    if (options.paths.empty()) {
        return "doc needs a file argument";
    }
    if (options.outDir && options.isStdout) {
        return "doc takes one of --out and --stdout";
    }
    if (options.paths.size() > 1 && !options.outDir) {
        return "doc writes several files only with --out DIR";
    }
    return std::nullopt;
}

// Where each file's document goes under --out, or why two land on one name
std::expected<std::vector<std::string>, std::string> targetsOf(const DocOptions& options,
                                                               std::string_view extension) {
    std::vector<std::string> targets;
    std::map<std::string, std::string> owners;
    for (const std::string& path : options.paths) {
        const std::string stem = std::filesystem::path{path}.stem().string();
        const std::string target =
            (std::filesystem::path{*options.outDir} / (stem + std::string{extension})).string();
        const auto [owner, isNew] = owners.emplace(target, path);
        if (!isNew) {
            return std::unexpected("doc would write " + target + " for both " + owner->second +
                                   " and " + path);
        }
        targets.push_back(target);
    }
    return targets;
}

bool writeWhole(const std::string& path, std::string_view text) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    const bool isWritten = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && isWritten;
}

// Documents one file, false when it did not check or could not be written
bool documentOne(const std::string& path, DocFormat format, const std::string* target) {
    const auto file = doc::documentProgram(path);
    if (!file) {
        for (const std::string& fault : file.error()) {
            printTo(stderr, fault);
        }
        return false;
    }
    const std::string text =
        format == DocFormat::JSON ? doc::renderJSON(*file) : doc::renderMarkdown(*file);
    if (target == nullptr) {
        std::fwrite(text.data(), 1, text.size(), stdout);
        return true;
    }
    if (!writeWhole(*target, text)) {
        printTo(stderr, "geas: could not write " + *target);
        return false;
    }
    printTo(stderr, "[geas] wrote " + *target);
    return true;
}

}  // namespace

int runDoc(std::span<char*> args) {
    const auto options = readOptions(args);
    if (!options) {
        return usageError(options.error());
    }
    if (const auto fault = optionsFault(*options)) {
        return usageError(*fault);
    }
    const DocFormat format = options->format.value_or(DocFormat::Markdown);
    if (!options->outDir) {
        const bool isDone = documentOne(options->paths.front(), format, nullptr);
        std::fflush(stdout);
        return isDone ? exitSuccess : exitFailure;
    }
    const auto targets = targetsOf(*options, format == DocFormat::JSON ? ".json" : ".md");
    if (!targets) {
        return usageError(targets.error());
    }
    std::error_code error;
    std::filesystem::create_directories(*options->outDir, error);
    if (error) {
        printTo(stderr, "geas: could not make the directory " + *options->outDir);
        return exitFailure;
    }
    bool isClean = true;
    for (std::size_t i = 0; i < options->paths.size(); ++i) {
        isClean = documentOne(options->paths[i], format, &(*targets)[i]) && isClean;
    }
    return isClean ? exitSuccess : exitFailure;
}

}  // namespace geas
