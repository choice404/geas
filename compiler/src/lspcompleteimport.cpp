// The items of an import line: at the dotted path typed so far, every
// package directory and every module under each directory the loader
// searches, beside the file first and then the homes, see lspcomplete.hpp
#include <algorithm>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>

#include "lspcomplete.hpp"

namespace geas::lsp {

namespace {

constexpr std::string_view extension = ".geas";

std::vector<std::string> searchRoots(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    std::vector<std::string> roots{slash == std::string::npos ? "." : path.substr(0, slash)};
    const char* home = std::getenv("GEAS_HOME");
    if (home != nullptr && home[0] != '\0') {
        roots.emplace_back(home);
    }
    roots.emplace_back("lib");
    roots.emplace_back("/usr/local/share/geas");
    roots.emplace_back("/usr/share/geas");
    return roots;
}

// The path segments typed before the word, each followed by its dot
std::string typedDirectory(const Scan& scan) {
    int at = scan.before;
    std::vector<std::string_view> segments;
    while (tokenKind(scan, at) == TokenKind::Dot && tokenKind(scan, at - 1) == TokenKind::Ident) {
        segments.push_back(tokenText(scan, at - 1));
        at -= 2;
    }
    std::string out;
    for (auto segment = segments.rbegin(); segment != segments.rend(); ++segment) {
        out.append("/").append(*segment);
    }
    return out;
}

void addEntries(Items& items, const std::string& directory) {
    DIR* handle = ::opendir(directory.c_str());
    if (handle == nullptr) {
        return;
    }
    while (const dirent* entry = ::readdir(handle)) {
        const std::string name = entry->d_name;
        struct stat info{};
        if (name.starts_with(".") || ::stat((directory + "/" + name).c_str(), &info) != 0) {
            continue;
        }
        const bool isModule = S_ISREG(info.st_mode) && name.ends_with(extension) &&
                              name.size() > extension.size();
        const std::string label =
            isModule ? name.substr(0, name.size() - extension.size()) : name;
        const std::string line = directory + "/" + name;
        if (isModule || S_ISDIR(info.st_mode)) {
            items.push_back(Item{label, isModule ? itemkind::file : itemkind::module,
                                 isModule ? "module" : "package", "`" + line + "`",
                                 Rank::Global, {}, {}});
        }
    }
    ::closedir(handle);
}

}  // namespace

Items importItems(const Scan& scan, const std::string& path) {
    Items items;
    const std::string typed = typedDirectory(scan);
    for (const std::string& root : searchRoots(path)) {
        addEntries(items, root + typed);
    }
    return items;
}

}  // namespace geas::lsp
