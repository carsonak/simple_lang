/// @file
/// @brief Implementation of the cache of compiled modules.

#include "build_cache.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <vector>

#include <llvm/ADT/StringRef.h>
#include <llvm/Support/SHA256.h>

#include "slang/support/format.hpp"

namespace slang::driver {

namespace {

/// @brief Describes this compiler, so that a new one never uses old objects.
/// @return Version, and path, size and time of the running executable; its
///         contents would take longer to read than most builds.
std::string compiler_identity()
{
    std::string id = SLANG_VERSION;
    struct stat info{};
    if (::stat("/proc/self/exe", &info) == 0) {
        std::error_code ec;
        id += support::format(
            " {} {} {}.{}",
            std::filesystem::read_symlink("/proc/self/exe", ec).string(),
            info.st_size, info.st_mtim.tv_sec, info.st_mtim.tv_nsec);
    }
    return id;
}

/// @brief Feeds a text and its length, so that two texts never run together.
/// @param hash Receives the bytes.
/// @param text What to feed.
void feed(llvm::SHA256& hash, std::string_view text)
{
    hash.update(support::format("{}:", text.size()));
    hash.update(llvm::StringRef(text.data(), text.size()));
}

} // namespace

std::filesystem::path cache_directory()
{
    if (const char* own = std::getenv("SLANG_CACHE_DIR"); own != nullptr && *own != '\0')
        return own;
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && *xdg != '\0')
        return std::filesystem::path(xdg) / "slang";
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0')
        return std::filesystem::path(home) / ".cache" / "slang";
    return {};
}

ModuleKeys::ModuleKeys(const LoadedModules& modules, std::string options)
    : modules_(modules), options_(compiler_identity() + "\n" + std::move(options))
{
}

const std::string& ModuleKeys::key(const std::string& module)
{
    if (const auto found = keys_.find(module); found != keys_.end())
        return found->second;
    llvm::SHA256 hash;
    feed(hash, options_);
    feed(hash, module);
    if (const auto files = modules_.module_files.find(module);
        files != modules_.module_files.end()) {
        for (const std::uint32_t id : files->second) {
            const auto& buffer = *modules_.buffers.at(id - 1);
            feed(hash, buffer.name());
            feed(hash, buffer.content());
        }
    }
    // Imports form no cycle, so this ends.
    if (const auto imports = modules_.direct_imports.find(module);
        imports != modules_.direct_imports.end()) {
        for (const std::string& name : imports->second)
            feed(hash, key(name));
    }
    std::string text;
    for (const std::uint8_t byte : hash.final())
        text += support::format("{:02x}", byte);
    return keys_[module] = std::move(text);
}

std::filesystem::path cached_object(const std::filesystem::path& directory,
                                    const std::string& key)
{
    return directory / "objects" / key.substr(0, 2) / (key + ".o");
}

bool usable_object(const std::filesystem::path& object)
{
    std::ifstream file(object, std::ios::binary);
    std::array<char, 4> magic{};
    return file.read(magic.data(), magic.size()) &&
           magic == std::array<char, 4>{'\x7f', 'E', 'L', 'F'};
}

void touch_object(const std::filesystem::path& object)
{
    std::error_code ec;
    std::filesystem::last_write_time(
        object, std::filesystem::file_time_type::clock::now(), ec);
}

void trim_cache(const std::filesystem::path& directory, std::uintmax_t limit)
{
    struct Entry {
        std::filesystem::file_time_type used;
        std::uintmax_t size;
        std::filesystem::path path;
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(
             directory / "objects", ec);
         !ec && it != std::filesystem::recursive_directory_iterator();
         it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        const auto size = it->file_size(ec);
        entries.push_back({it->last_write_time(ec), size, it->path()});
        total += size;
    }
    if (total <= limit)
        return;
    std::ranges::sort(entries, {}, &Entry::used);
    for (const Entry& entry : entries) {
        if (total <= limit)
            break;
        if (std::filesystem::remove(entry.path, ec))
            total -= entry.size;
    }
}

} // namespace slang::driver
