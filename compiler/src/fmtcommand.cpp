// The geas fmt and fmt-verify commands. A directory argument stands for
// every .geas file under it, sorted, hidden directories skipped, and "-"
// stands for standard input, formatted onto standard output. A file that
// does not parse prints the faults geas parse prints, is left as it is,
// and fails the run, and the run goes on to the files after it
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "fmt.hpp"
#include "source.hpp"

namespace geas {

namespace {

constexpr int exitSuccess = 0;
constexpr int exitFailure = 1;
constexpr std::string_view sourceExtension = ".geas";
constexpr std::string_view stdinArgument = "-";
constexpr std::string_view stdinName = "<stdin>";

// What the fmt command does with each file
enum class FormatMode {
    Write,
    Check,
    Print,
};

void printTo(std::FILE* stream, std::string_view text) {
    std::fwrite(text.data(), 1, text.size(), stream);
    std::fputc('\n', stream);
}

void printFaults(std::string_view path, std::string_view text, const FormatFault& fault) {
    if (fault.isMeaningMoved) {
        printTo(stderr, "geas: fmt could not keep the meaning of " + std::string{path} +
                            ", left it as it was");
        return;
    }
    for (const Diagnostic& diagnostic : fault.lexFaults) {
        printTo(stderr, renderDiagnostic(path, text, diagnostic));
    }
    for (const Diagnostic& diagnostic : fault.parseFaults) {
        printTo(stderr, renderDiagnostic(path, text, diagnostic));
    }
}

bool isHidden(const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    return name.size() > 1 && name.front() == '.';
}

// Every .geas file under a directory, hidden directories left out
std::vector<std::string> sourcesUnder(const std::string& root) {
    std::vector<std::string> found;
    std::error_code error;
    auto it = std::filesystem::recursive_directory_iterator(root, error);
    for (; !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        const std::filesystem::path& path = it->path();
        if (it->is_directory(error) && isHidden(path)) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(error) && path.extension() == sourceExtension) {
            found.push_back(path.generic_string());
        }
    }
    if (error) {
        printTo(stderr, "geas: could not walk the directory " + root);
    }
    std::sort(found.begin(), found.end());
    return found;
}

// The files the arguments name, each directory standing for its sources
std::vector<std::string> expandPaths(const std::vector<std::string>& args) {
    std::vector<std::string> files;
    for (const std::string& arg : args) {
        std::error_code error;
        if (!std::filesystem::is_directory(arg, error)) {
            files.push_back(arg);
            continue;
        }
        const std::vector<std::string> under = sourcesUnder(arg);
        files.insert(files.end(), under.begin(), under.end());
    }
    return files;
}

bool writeWhole(const std::string& path, std::string_view text) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    const bool isWritten = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && isWritten;
}

// Loads the file a path names, or standard input for "-"
std::expected<Source, SourceError> loadNamed(const std::string& path) {
    if (path == stdinArgument) {
        return loadStandardInput(stdinName);
    }
    return loadSource(path);
}

// Formats one file in the given mode, false when the run should fail.
// Standard input has nowhere to be written back, so a rewrite prints it
bool formatOne(const std::string& path, FormatMode mode) {
    const auto source = loadNamed(path);
    if (!source) {
        printTo(stderr, "geas: cannot read source file: " +
                            std::string{sourceErrorMessage(source.error())});
        return false;
    }
    const auto formatted = formatSource(source->text);
    if (!formatted) {
        printFaults(source->path, source->text, formatted.error());
        return false;
    }
    const bool isStdin = path == stdinArgument;
    if (mode == FormatMode::Print || (isStdin && mode == FormatMode::Write)) {
        std::fwrite(formatted->data(), 1, formatted->size(), stdout);
        return true;
    }
    if (*formatted == source->text) {
        return true;
    }
    if (mode == FormatMode::Check) {
        printTo(stdout, source->path);
        return false;
    }
    if (!writeWhole(path, *formatted)) {
        printTo(stderr, "geas: could not write " + path);
        return false;
    }
    return true;
}

void printFormatUsage() {
    printTo(stderr, "usage: geas fmt [--check | --stdout] <file or directory or ->...");
}

}  // namespace

int runFormat(std::span<char*> args) {
    FormatMode mode = FormatMode::Write;
    std::vector<std::string> paths;
    for (const char* arg : args) {
        const std::string_view text{arg};
        const bool isFlag = text == "--check" || text == "--stdout";
        if (isFlag && mode != FormatMode::Write) {
            printTo(stderr, "geas: fmt takes one of --check and --stdout");
            return exitFailure;
        }
        if (isFlag) {
            mode = text == "--check" ? FormatMode::Check : FormatMode::Print;
            continue;
        }
        paths.emplace_back(text);
    }
    if (paths.empty()) {
        printTo(stderr, "geas: fmt needs a file argument");
        printFormatUsage();
        return exitFailure;
    }
    bool isClean = true;
    for (const std::string& path : expandPaths(paths)) {
        isClean = formatOne(path, mode) && isClean;
    }
    std::fflush(stdout);
    return isClean ? exitSuccess : exitFailure;
}

int runFormatVerify(std::span<char*> args) {
    std::vector<std::string> paths(args.begin(), args.end());
    int failed = 0;
    for (const std::string& path : expandPaths(paths)) {
        const auto source = loadSource(path);
        const auto first = source ? formatSource(source->text)
                                  : std::expected<std::string, FormatFault>{};
        if (!source || (!first && !first.error().isMeaningMoved)) {
            printTo(stdout, "skip " + path);
            continue;
        }
        if (!first) {
            printTo(stdout, "FAIL " + path + ": the formatted text does not keep its meaning");
            ++failed;
            continue;
        }
        const auto second = formatSource(*first);
        if (!second || *second != *first) {
            printTo(stdout, "FAIL " + path + ": a second pass moves the formatted text");
            ++failed;
            continue;
        }
        printTo(stdout, "ok " + path);
    }
    std::fflush(stdout);
    return failed == 0 ? exitSuccess : exitFailure;
}

}  // namespace geas
