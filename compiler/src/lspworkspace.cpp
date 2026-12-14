// The workspace scan and the table of which program loads which file, see
// lspworkspace.hpp
#include "lspworkspace.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <dirent.h>
#include <sys/stat.h>

#include "lexer.hpp"
#include "lsptext.hpp"
#include "source.hpp"
#include "utf8.hpp"

namespace geas::lsp {

namespace {

constexpr std::string_view extension = ".geas";
constexpr int maxDepth = 64;

// The directories the loader searches after the root file's own, in order
std::vector<std::string> searchHomes() {
    std::vector<std::string> homes;
    const char* home = std::getenv("GEAS_HOME");
    if (home != nullptr && home[0] != '\0') {
        homes.push_back(absolutePath(home));
    }
    homes.push_back(absolutePath("lib"));
    homes.emplace_back("/usr/local/share/geas");
    homes.emplace_back("/usr/share/geas");
    return homes;
}

bool isSkipped(std::string_view name) {
    return name.starts_with(".") || name == "target" || name == "node_modules";
}

std::string directoryOf(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? "." : slash == 0 ? "/" : path.substr(0, slash);
}

void logLine(const std::string& text) {
    std::fprintf(stderr, "geas lsp: %s\n", text.c_str());
}

// The dotted paths a source imports, read off its tokens, none for a text
// past the size limit or not UTF-8
std::vector<std::string> importsOf(std::string_view text, const WorkspaceLimits& limits) {
    std::vector<std::string> found;
    if (static_cast<std::int64_t>(text.size()) > limits.maxFileBytes || !isValidUTF8(text)) {
        return found;
    }
    const std::vector<Token> tokens = lex(text).tokens;
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
        if (tokens[i].kind != TokenKind::KwImport) {
            continue;
        }
        std::string path;
        for (std::size_t k = i + 1; k < tokens.size(); ++k) {
            const Token& token = tokens[k];
            const bool isPart = token.kind == TokenKind::Ident || token.kind == TokenKind::Dot;
            if (!isPart || (k > i + 1 && token.hasNewlineBefore)) {
                break;
            }
            path.append(text.substr(static_cast<std::size_t>(token.lo),
                                    static_cast<std::size_t>(token.hi - token.lo)));
        }
        found.push_back(std::move(path));
    }
    return found;
}

}  // namespace

Workspace::Workspace(std::string root, WorkspaceLimits limits,
                     const std::map<std::string, std::string>& open, ImportCache& cache)
    : root_{absolutePath(root)}, limits_{limits}, homes_{searchHomes()}, cache_{cache} {
    walk(root_, 0);
    std::ranges::sort(files_);
    for (const std::string& file : files_) {
        readImports(file, open);
    }
    for (const std::string& file : files_) {
        for (const std::string& loaded : programOf(file)) {
            loadedBy_[loaded].insert(file);
        }
    }
}

void Workspace::walk(const std::string& directory, int depth) {
    DIR* handle = depth > maxDepth || isTruncated_ ? nullptr : ::opendir(directory.c_str());
    if (handle == nullptr) {
        return;
    }
    std::vector<std::string> names;
    while (const dirent* entry = ::readdir(handle)) {
        names.emplace_back(entry->d_name);
    }
    ::closedir(handle);
    std::ranges::sort(names);
    for (const std::string& name : names) {
        const std::string path = directory + "/" + name;
        struct stat info{};
        if (isSkipped(name) || ::lstat(path.c_str(), &info) != 0) {
            continue;
        }
        if (S_ISDIR(info.st_mode)) {
            walk(path, depth + 1);
            continue;
        }
        if (!S_ISREG(info.st_mode) || !name.ends_with(extension)) {
            continue;
        }
        if (info.st_size > limits_.maxFileBytes) {
            logLine("the workspace scan stepped over " + path + ", past " +
                    std::to_string(limits_.maxFileBytes) + " bytes");
            continue;
        }
        if (files_.size() >= limits_.maxFiles) {
            logLine("the workspace scan stopped at " + std::to_string(limits_.maxFiles) +
                    " files under " + root_);
            isTruncated_ = true;
            return;
        }
        files_.push_back(path);
        known_.insert(path);
    }
}

// The imports of a file and, depth first, of every file they reach
void Workspace::readImports(const std::string& path,
                            const std::map<std::string, std::string>& open) {
    if (imports_.contains(path)) {
        return;
    }
    const auto found = open.find(path);
    imports_[path] = found == open.end() ? diskImports(path) : importsOf(found->second, limits_);
    const std::string directory = directoryOf(path);
    for (const std::string& import : std::vector<std::string>{imports_[path]}) {
        const std::string target = resolve(directory, import);
        if (!target.empty()) {
            readImports(target, open);
        }
    }
}

// The imports of a file on disk, from the cache while its stamp holds
std::vector<std::string> Workspace::diskImports(const std::string& path) {
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0) {
        cache_.erase(path);
        return {};
    }
    const DiskStamp stamp{static_cast<std::uint64_t>(info.st_ino), info.st_size,
                          info.st_mtim.tv_sec, info.st_mtim.tv_nsec};
    if (const auto cached = cache_.find(path); cached != cache_.end() && cached->second.stamp == stamp) {
        return cached->second.imports;
    }
    const auto source = loadSource(path);
    std::vector<std::string> imports = source ? importsOf(source->text, limits_) : std::vector<std::string>{};
    cache_[path] = CachedImports{stamp, imports};
    return imports;
}

// An import as the loader resolves it from a root in a directory: beside
// the root first, then under each home
std::string Workspace::resolve(const std::string& rootDirectory, const std::string& import) const {
    const std::string key = rootDirectory + '\n' + import;
    if (const auto known = resolved_.find(key); known != resolved_.end()) {
        return known->second;
    }
    std::string relative;
    for (const char c : import) {
        relative.push_back(c == '.' ? '/' : c);
    }
    relative.append(extension);
    std::vector<std::string> bases{rootDirectory};
    bases.insert(bases.end(), homes_.begin(), homes_.end());
    for (const std::string& base : bases) {
        const std::string candidate = absolutePath(base + "/" + relative);
        struct stat info{};
        if (known_.contains(candidate) || imports_.contains(candidate) ||
            (::stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode))) {
            resolved_[key] = candidate;
            return candidate;
        }
    }
    resolved_[key] = {};
    return {};
}

// Every file the program rooted at a file loads, the root left out
std::set<std::string> Workspace::programOf(const std::string& root) const {
    std::set<std::string> loaded;
    std::deque<std::string> next{root};
    const std::string directory = directoryOf(root);
    while (!next.empty()) {
        const std::string path = next.front();
        next.pop_front();
        const auto found = imports_.find(path);
        if (found == imports_.end()) {
            continue;
        }
        for (const std::string& import : found->second) {
            const std::string target = resolve(directory, import);
            if (!target.empty() && target != root && loaded.insert(target).second) {
                next.push_back(target);
            }
        }
    }
    return loaded;
}

std::vector<std::string> Workspace::rootsLoading(const std::string& path) const {
    const auto found = loadedBy_.find(absolutePath(path));
    if (found == loadedBy_.end()) {
        return {};
    }
    return {found->second.begin(), found->second.end()};
}

}  // namespace geas::lsp
