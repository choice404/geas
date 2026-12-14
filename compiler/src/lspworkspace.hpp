// What the language server knows of the workspace beyond the open buffers:
// every .geas file under the root the client named at initialize, what each
// one imports, and, turned around, every file whose program loads a given
// file, so references and rename read the files that use a declaration
// even when no buffer holds them. The scan skips hidden directories,
// target, and node_modules, stops at a count of files, and steps over a
// file past a size, logging both. It is built the first time references or
// rename asks and dropped whenever a buffer or a watched file changes;
// the imports of a file on disk outlive it in an ImportCache, read again
// once the file's inode, size, or modification time moves or a watched
// change names it
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace geas::lsp {

// How far the scan goes, the defaults overridden by initializationOptions
struct WorkspaceLimits {
    std::size_t maxFiles = 10000;
    std::int64_t maxFileBytes = 4 * 1024 * 1024;
};

// A file on disk as stat sees it, which a cached read must still match
struct DiskStamp {
    std::uint64_t inode = 0;
    std::int64_t size = 0;
    std::int64_t seconds = 0;
    std::int64_t nanoseconds = 0;

    bool operator==(const DiskStamp&) const = default;
};

// The dotted imports of a file read from disk, under the stamp it had
struct CachedImports {
    DiskStamp stamp;
    std::vector<std::string> imports;
};

using ImportCache = std::map<std::string, CachedImports>;

class Workspace {
public:
    /**
     * Scans the root and reads the imports of every file found, an open
     * buffer's text standing in for its file.
     * @params root - the root directory, limits - the scan's limits,
     * open - the text of every open buffer by its absolute path, cache -
     * the imports read from disk by earlier scans, kept up to date
     */
    Workspace(std::string root, WorkspaceLimits limits,
              const std::map<std::string, std::string>& open, ImportCache& cache);

    /**
     * Every file under the root whose program loads a file, the way geas
     * check loads it from that file as its root, the file itself left out.
     * @params path - the absolute path of the loaded file
     * @returns {std::vector<std::string>} - the roots, sorted
     */
    std::vector<std::string> rootsLoading(const std::string& path) const;

    const std::vector<std::string>& files() const { return files_; }
    bool isTruncated() const { return isTruncated_; }

private:
    void walk(const std::string& directory, int depth);
    void readImports(const std::string& path, const std::map<std::string, std::string>& open);
    std::vector<std::string> diskImports(const std::string& path);
    std::set<std::string> programOf(const std::string& root) const;
    std::string resolve(const std::string& rootDirectory, const std::string& import) const;

    std::string root_;
    WorkspaceLimits limits_;
    std::vector<std::string> homes_;
    std::vector<std::string> files_;
    std::set<std::string> known_;
    std::map<std::string, std::vector<std::string>> imports_;
    std::map<std::string, std::set<std::string>> loadedBy_;
    mutable std::map<std::string, std::string> resolved_;
    ImportCache& cache_;
    bool isTruncated_ = false;
};

}  // namespace geas::lsp
