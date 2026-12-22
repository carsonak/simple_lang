/// @file
/// @brief Implementation of the cache of compiled modules.

#include "build_cache.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cstdint>
#include <variant>
#include <cstdlib>
#include <fstream>
#include <vector>

#include <llvm/ADT/StringRef.h>
#include <llvm/Support/SHA256.h>

#include "slang/support/format.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/statements.hpp"
#include "slang/hir/module.hpp"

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

std::optional<std::uintmax_t> parse_size(std::string_view text)
{
    if (text.empty())
        return std::nullopt;
    std::uintmax_t unit = 1;
    switch (text.back()) {
    case 'K': unit = 1ULL << 10U; break;
    case 'M': unit = 1ULL << 20U; break;
    case 'G': unit = 1ULL << 30U; break;
    case 'T': unit = 1ULL << 40U; break;
    default: break;
    }
    if (unit != 1)
        text.remove_suffix(1);
    std::uintmax_t number = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (ec != std::errc() || end != text.data() + text.size() || text.empty() ||
        number > UINTMAX_MAX / unit)
        return std::nullopt;
    return number * unit;
}

std::expected<CacheSettings, std::string>
cache_settings(std::string_view dir_option, std::string_view limit_option,
               const module::ModuleSearchConfig& project)
{
    // The first of option, environment, and slang.toml that says something.
    const auto pick = [](std::string_view option, const char* variable,
                         std::string_view file) -> std::string {
        if (!option.empty())
            return std::string(option);
        if (const char* value = std::getenv(variable); value != nullptr && *value != '\0')
            return value;
        return std::string(file);
    };
    CacheSettings settings;
    std::string dir = pick(dir_option, "SLANG_CACHE_DIR", {});
    if (dir.empty() && !project.manifest.cache_dir.empty())
        dir = (project.project_root / project.manifest.cache_dir).string();
    if (!dir.empty()) {
        settings.directory = dir;
    } else if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && *xdg != '\0') {
        settings.directory = std::filesystem::path(xdg) / "slang";
    } else if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        settings.directory = std::filesystem::path(home) / ".cache" / "slang";
    }
    const std::string limit =
        pick(limit_option, "SLANG_CACHE_LIMIT", project.manifest.cache_limit);
    if (!limit.empty()) {
        const auto bytes = parse_size(limit);
        if (!bytes)
            return std::unexpected(support::format(
                "cache limit '{}' is no size; write it like 512M or 2G", limit));
        settings.limit = *bytes;
    }
    return settings;
}

CacheContents cache_contents(const std::filesystem::path& directory)
{
    CacheContents contents;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(directory / "objects", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        contents.bytes += it->file_size(ec);
        ++contents.files;
    }
    return contents;
}

namespace {

/// @brief Writes a number of bytes for people.
/// @param bytes The number.
/// @return Such as `512 B`, `3.4 MiB` or `1.0 GiB`.
std::string human_size(std::uintmax_t bytes)
{
    constexpr std::array units{"KiB", "MiB", "GiB", "TiB"};
    if (bytes < 1024)
        return support::format("{} B", bytes);
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    for (value /= 1024; value >= 1024 && unit + 1 < units.size(); value /= 1024)
        ++unit;
    return support::format("{:.1f} {}", value, units[unit]);
}

} // namespace

int cache_command(const CacheSettings& cache, bool clean, bool trim, std::ostream& out,
                  std::ostream& err)
{
    if (cache.directory.empty()) {
        err << "error: no cache: set SLANG_CACHE_DIR, XDG_CACHE_HOME or HOME\n";
        return 1;
    }
    if (clean) {
        std::error_code ec;
        std::filesystem::remove_all(cache.directory / "objects", ec);
        if (ec) {
            err << support::format("error: cannot empty {}: {}\n",
                                   cache.directory.string(), ec.message());
            return 1;
        }
        return 0;
    }
    if (trim)
        trim_cache(cache.directory, cache.limit);
    const CacheContents contents = cache_contents(cache.directory);
    out << support::format("directory  {}\nsize       {} of {}\nfiles      {}\n",
                           cache.directory.string(), human_size(contents.bytes),
                           human_size(cache.limit), contents.files);
    return 0;
}

ModuleKeys::ModuleKeys(const LoadedModules& modules, const hir::HirModule& hir,
                       std::string options)
    : modules_(modules), hir_(hir),
      options_(compiler_identity() + "\n" + std::move(options))
{
}

std::string interface_text(std::string_view text, const ast::Program& program)
{
    // Bodies to leave out, as [from, to) offsets.
    std::vector<std::pair<std::size_t, std::size_t>> bodies;
    const auto blank = [&](const ast::FunDecl& fn, bool owner_generic) {
        if (fn.body == nullptr || owner_generic || !fn.generics.empty() ||
            !fn.owner_generics.empty())
            return;
        const auto& span = fn.body->span;
        bodies.emplace_back(span.start.offset,
                            std::min(text.size(), span.start.offset + span.length));
    };
    for (const ast::Item* item : program.items) {
        if (const auto* fn = std::get_if<ast::FunDecl>(&item->kind)) {
            blank(*fn, false);
        } else if (const auto* st = std::get_if<ast::StructDecl>(&item->kind)) {
            for (const ast::FunDecl* m : st->methods)
                blank(*m, !st->generics.empty());
        } else if (const auto* en = std::get_if<ast::EnumDecl>(&item->kind)) {
            for (const ast::FunDecl* m : en->methods)
                blank(*m, !en->generics.empty());
        }
    }
    // A body keeps only its newlines, so that what follows keeps its line,
    // and a body of another length on the same lines gives the same text.
    std::ranges::sort(bodies);
    std::string out;
    std::size_t at = 0;
    for (const auto& [from, to] : bodies) {
        if (from < at)
            continue;
        out.append(text.substr(at, from - at));
        for (std::size_t i = from; i < to; ++i) {
            if (text[i] == '\n')
                out.push_back('\n');
        }
        at = to;
    }
    out.append(text.substr(at));
    return out;
}

const std::string& ModuleKeys::interface_key(const std::string& module)
{
    if (const auto found = interface_keys_.find(module);
        found != interface_keys_.end())
        return found->second;
    llvm::SHA256 hash;
    feed(hash, options_);
    feed(hash, module);
    if (const auto files = modules_.module_files.find(module);
        files != modules_.module_files.end()) {
        for (const std::uint32_t id : files->second) {
            const auto& buffer = *modules_.buffers.at(id - 1);
            feed(hash, buffer.name());
            feed(hash, interface_text(buffer.content(),
                                      modules_.parsed.at(id - 1)->program));
        }
    }
    // What only a body shows, but a call from another module depends on.
    for (const auto& fn : hir_.functions) {
        if (fn.module == module && !fn.is_instance)
            feed(hash, support::format("{} {} {} {}", fn.name, fn.allocates,
                                       fn.is_suspending, fn.has_loop));
    }
    if (const auto imports = modules_.direct_imports.find(module);
        imports != modules_.direct_imports.end()) {
        for (const std::string& name : imports->second)
            feed(hash, interface_key(name));
    }
    std::string text;
    for (const std::uint8_t byte : hash.final())
        text += support::format("{:02x}", byte);
    return interface_keys_[module] = std::move(text);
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
    // An object depends on what its imports show, not on their bodies.
    if (const auto imports = modules_.direct_imports.find(module);
        imports != modules_.direct_imports.end()) {
        for (const std::string& name : imports->second)
            feed(hash, interface_key(name));
    }
    // Codegen for `*I` patterns on `Any` reads the whole-program `any_fits`
    // table; hash it by canonical type names so adding a boxed type invalidates
    // cached objects that may match on it.
    if (!hir_.any_fits.empty()) {
        std::vector<std::pair<std::string, std::vector<std::string>>> entries;
        entries.reserve(hir_.any_fits.size());
        for (const auto& [iface, types] : hir_.any_fits) {
            std::vector<std::string> names;
            names.reserve(types.size());
            for (const hir::TypeId t : types)
                names.push_back(hir_.types.to_string(t));
            std::ranges::sort(names);
            entries.emplace_back(hir_.types.to_string(iface), std::move(names));
        }
        std::ranges::sort(entries);
        for (const auto& [iface_name, names] : entries) {
            feed(hash, iface_name);
            for (const auto& n : names)
                feed(hash, n);
        }
    }
    std::string text;
    for (const std::uint8_t byte : hash.final())
        text += support::format("{:02x}", byte);
    return keys_[module] = std::move(text);
}

std::filesystem::path cached_object(const std::filesystem::path& directory,
                                    const std::string& key, bool bitcode)
{
    return directory / "objects" / key.substr(0, 2) /
           (key + (bitcode ? ".bc" : ".o"));
}

std::filesystem::path cached_executable(const std::filesystem::path& directory,
                                        std::string_view program,
                                        std::string_view purpose)
{
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(program, ec);
    llvm::SHA256 hash;
    feed(hash, purpose);
    feed(hash, ec ? std::string(program) : absolute.string());
    std::string name;
    for (const std::uint8_t byte : hash.final())
        name += support::format("{:02x}", byte);
    return directory / "objects" / purpose / name;
}

std::filesystem::path thin_cache(const std::filesystem::path& directory)
{
    return directory / "objects" / "thinlto";
}

bool usable_object(const std::filesystem::path& object)
{
    std::ifstream file(object, std::ios::binary);
    std::array<char, 4> magic{};
    return file.read(magic.data(), magic.size()) &&
           (magic == std::array<char, 4>{'\x7f', 'E', 'L', 'F'} ||
            magic == std::array<char, 4>{'B', 'C', '\xc0', '\xde'});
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
