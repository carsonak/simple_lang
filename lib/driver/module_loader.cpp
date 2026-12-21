/// @file
/// @brief Finds, reads, and orders the modules that a program imports.

#include "module_loader.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <system_error>
#include <unistd.h>
#include <utility>

#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/module/lockfile.hpp"
#include "slang/module/manifest.hpp"
#include "slang/support/format.hpp"
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"

namespace slang::driver {

std::expected<std::string, std::string> read_file_contents(const std::string& path)
{
    // Reading a directory as a stream fails with an exception, not an error.
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec))
        return std::unexpected(support::format(
            "'{}' is a directory; name a .sl file in it", path));
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::unexpected(support::format("failed to open '{}'", path));

    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    if (file.bad())
        return std::unexpected(support::format("failed to read '{}'", path));
    return content;
}

std::filesystem::path get_self_exe_dir()
{
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0)
        return {};
    buf[n] = '\0';
    return std::filesystem::path(buf).parent_path();
}

module::ModuleSearchConfig
build_search_config(const std::filesystem::path& entry_dir,
                    std::string_view std_override)
{
    module::ModuleSearchConfig cfg;
    std::error_code ec;
    std::filesystem::path cur =
        entry_dir.empty() ? std::filesystem::current_path(ec)
                          : std::filesystem::absolute(entry_dir, ec);
    while (!cur.empty()) {
        if (std::filesystem::exists(cur / "slang.toml", ec)) {
            cfg.project_root = cur;
            if (auto m = module::load_manifest_file(cur / "slang.toml"))
                cfg.manifest = std::move(*m);
            if (std::filesystem::exists(cur / "slang.lock", ec)) {
                if (auto l = module::load_lockfile_file(cur / "slang.lock"))
                    cfg.lockfile = std::move(*l);
            }
            break;
        }
        if (cur == cur.parent_path())
            break;
        cur = cur.parent_path();
    }
    if (cfg.project_root.empty()) {
        // `slangc main.sl` names no directory: look in the current one.
        cfg.project_root = entry_dir.empty() ? "." : entry_dir;
    }

    if (!std_override.empty()) {
        cfg.std_root = std::filesystem::path(std_override);
    } else if (const char* env_std = std::getenv("SLANG_STD_PATH")) {
        cfg.std_root = std::filesystem::path(env_std);
    } else {
        const auto exe_dir = get_self_exe_dir();
        if (!exe_dir.empty() &&
            std::filesystem::exists(exe_dir / "../../std", ec)) {
            cfg.std_root = std::filesystem::weakly_canonical(
                exe_dir / "../../std", ec);
        } else if (!cfg.project_root.empty() &&
                   std::filesystem::exists(cfg.project_root / "std", ec)) {
            cfg.std_root = cfg.project_root / "std";
        } else if (std::filesystem::exists(SLANG_SOURCE_STD_DIR, ec)) {
            // Running from a build directory, wherever it is.
            cfg.std_root = SLANG_SOURCE_STD_DIR;
        }
    }
    return cfg;
}

namespace {

/// Stands for the entry file in the graph of modules.
constexpr std::string_view kEntryModule = "__entry__";

/// Every file needs it: it declares the types known without an import, and
/// `String`, which every format string makes.
constexpr std::string_view kCoreModule = "std.core";

/// @brief Key for a cached parsed foreign (`std` or package) source file.
struct ParsedFileKey {
    std::string path;      ///< File path on disk.
    std::uint32_t file_id; ///< Assigned `SourceBuffer::file_id()`.

    /// @brief Strict weak ordering for `std::map`.
    auto operator<=>(const ParsedFileKey&) const = default;
};

/// @brief Cached immutable source buffer and AST for a foreign file.
struct ParsedFileEntry {
    std::filesystem::file_time_type mtime{}; ///< Last write time when parsed.
    std::uintmax_t size = 0;                 ///< File size in bytes when parsed.
    std::shared_ptr<const source::SourceBuffer> buffer; ///< Cached source text.
    std::shared_ptr<const parser::ParseResult> parsed;  ///< Cached AST + arena.
};

/// @brief Process-wide thread-safe cache of parsed foreign (`std`/package) files.
struct ParsedFileCache {
    std::mutex mu;                              ///< Guards `entries`.
    std::map<ParsedFileKey, ParsedFileEntry> entries; ///< Cached files.
};

/// @brief Returns the process-wide parsed foreign file cache.
/// @return Reference to the singleton cache.
ParsedFileCache& parsed_file_cache()
{
    static ParsedFileCache cache;
    return cache;
}

/// @brief Reads the modules of one program, one after the other.
class ModuleLoader {
public:
    /// @brief Prepares the loading of one program's modules.
    /// @param cfg Where imports are looked up.
    /// @param logger Receives trace messages; may be null.
    /// @param diag Receives the errors.
    /// @param out Receives the modules.
    ModuleLoader(const module::ModuleSearchConfig& cfg, support::Logger* logger,
                 diag::DiagnosticEngine& diag, LoadedModules& out)
        : cfg_(cfg), logger_(logger), diag_(diag), out_(out)
    {
    }

    /// @brief Loads what the entry file needs, however indirectly.
    /// @param entry Parsed entry file.
    void run(const ast::Program& entry)
    {
        module::ModuleNode root{.name = std::string(kEntryModule)};
        add_imports(root, entry);
        load_all(std::move(root));
    }

    /// @brief Loads modules with their test files, and what those need.
    /// @param tests Modules to test.
    void run(std::span<const TestModule> tests)
    {
        module::ModuleNode root{.name = std::string(kEntryModule)};
        for (const TestModule& test : tests) {
            test_directories_[test.name] = test.directory;
            root.imports.push_back(test.name);
            queue_.push_back(Import{.from = root.name, .to = test.name, .span = {}});
        }
        load_all(std::move(root));
    }

private:
    /// @brief Loads everything in the queue, and what it imports in turn.
    /// @param root Stands for what is compiled.
    void load_all(module::ModuleNode root)
    {
        graph_[root.name] = std::move(root);
        // Loading a module adds its imports to the queue.
        for (std::size_t i = 0; i < queue_.size(); ++i) {
            const Import import = queue_[i];
            if (!graph_.contains(import.to))
                load(import);
        }
        if (!diag_.has_errors())
            order_modules();
    }

    /// @brief One `import` in a source file.
    struct Import {
        std::string from;        ///< Module with the import.
        std::string to;          ///< Module it names.
        source::SourceSpan span; ///< Where it stands.
    };

    /// @brief Queues the imports of a file.
    /// @param node Module that the file belongs to.
    /// @param file Parsed file.
    void add_imports(module::ModuleNode& node, const ast::Program& file)
    {
        for (const auto& import : file.imports) {
            std::string name;
            for (const std::string_view part : import.path) {
                if (!name.empty())
                    name += '.';
                name += part;
            }
            node.imports.push_back(name);
            queue_.push_back(Import{
                .from = node.name, .to = std::move(name), .span = import.span});
        }
        if (node.name != kCoreModule &&
            !std::ranges::contains(node.imports, kCoreModule)) {
            node.imports.emplace_back(kCoreModule);
            queue_.push_back(Import{.from = node.name,
                                    .to = std::string(kCoreModule),
                                    .span = {.start = file.span.start}});
        }
    }

    /// @brief Tells whether a module directory belongs to `std` or a package.
    /// @param dir Directory of the module.
    /// @return `true` when it lies below the root of either.
    [[nodiscard]] bool is_foreign(const std::filesystem::path& dir) const
    {
        const auto below = [&dir](std::filesystem::path root) {
            if (root.empty())
                return false;
            std::error_code ec;
            const auto rel = std::filesystem::relative(dir, root, ec);
            return !ec && !rel.empty() && *rel.begin() != "..";
        };
        if (below(cfg_.std_root))
            return true;
        for (const auto& pkg : cfg_.lockfile.packages) {
            std::filesystem::path root = pkg.root;
            if (root.is_relative() && !cfg_.project_root.empty())
                root = cfg_.project_root / root;
            if (below(root))
                return true;
        }
        return false;
    }

    /// @brief Finds, reads, and parses the files of a module.
    /// @param import The import that needs it.
    void load(const Import& import)
    {
        module::ModuleNode node{.name = import.to};
        const auto fail = [&](std::string message) {
            diag_.report(diag::Code::M0001, std::move(message), import.span);
        };
        const auto tested = test_directories_.find(import.to);
        const bool with_tests = tested != test_directories_.end();
        const std::expected<std::filesystem::path, std::string> dir =
            with_tests ? tested->second
                       : module::resolve_import_directory(import.to, cfg_);
        auto files = dir.and_then([&](const std::filesystem::path& path) {
            return module::discover_module_files(path, with_tests);
        });
        const bool foreign = !with_tests && dir && is_foreign(*dir);
        if (files) {
            node.directory = *dir;
            node.files = *std::move(files);
        } else {
            fail(std::move(files.error()));
        }
        for (const auto& path : node.files) {
            const auto file_id =
                static_cast<std::uint32_t>(out_.buffers.size() + 1);
            std::shared_ptr<const source::SourceBuffer> buf;
            std::shared_ptr<const parser::ParseResult> res;
            std::error_code stat_ec;
            const auto mtime =
                foreign ? std::filesystem::last_write_time(path, stat_ec)
                        : std::filesystem::file_time_type{};
            const auto fsize =
                foreign && !stat_ec ? std::filesystem::file_size(path, stat_ec)
                                    : std::uintmax_t{0};
            if (foreign && !stat_ec) {
                auto& cache = parsed_file_cache();
                const std::scoped_lock lock(cache.mu);
                const auto it =
                    cache.entries.find(ParsedFileKey{path.string(), file_id});
                if (it != cache.entries.end() && it->second.mtime == mtime &&
                    it->second.size == fsize) {
                    buf = it->second.buffer;
                    res = it->second.parsed;
                }
            }
            if (buf == nullptr) {
                auto text = read_file_contents(path.string());
                if (!text) {
                    fail(std::move(text.error()));
                    continue;
                }
                buf = std::make_shared<const source::SourceBuffer>(
                    path.string(), std::move(*text), file_id);
                const std::size_t errs_before = diag_.diagnostics().size();
                parser::Parser parser(*buf, diag_, logger_);
                res = std::make_shared<const parser::ParseResult>(
                    parser.parse_program());
                if (foreign && !stat_ec &&
                    diag_.diagnostics().size() == errs_before) {
                    auto& cache = parsed_file_cache();
                    const std::scoped_lock lock(cache.mu);
                    cache.entries.insert_or_assign(
                        ParsedFileKey{path.string(), file_id},
                        ParsedFileEntry{
                            .mtime = mtime,
                            .size = fsize,
                            .buffer = buf,
                            .parsed = res,
                        });
                }
            }
            out_.buffers.push_back(std::move(buf));
            if (foreign)
                out_.foreign_files.insert(out_.buffers.back()->file_id());
            out_.parsed.push_back(std::move(res));
            const ast::Program& program = out_.parsed.back()->program;
            programs_[import.to].push_back(&program);
            out_.module_files[import.to].push_back(
                out_.buffers.back()->file_id());
            add_imports(node, program);
        }
        if (!with_tests && !foreign && dir)
            read_test_names(import.to, *dir);
        graph_[import.to] = std::move(node);
    }

    /// @brief Collects the names that the test files of a module write.
    /// @param module The module.
    /// @param dir Its directory.
    /// @note The files are only read and split into tokens: they are not
    ///       compiled, and what is wrong in them is reported when they are.
    void read_test_names(const std::string& module, const std::filesystem::path& dir)
    {
        const auto files = module::discover_module_files(dir, true);
        if (!files)
            return;
        std::vector<std::string>& names = test_names_[module];
        for (const auto& path : *files) {
            if (!module::is_test_file(path))
                continue;
            auto text = read_file_contents(path.string());
            if (!text)
                continue;
            const source::SourceBuffer buffer(path.string(), std::move(*text), 0);
            diag::DiagnosticEngine quiet;
            lexer::Lexer lexer(buffer, quiet);
            for (const lexer::Token& token : lexer.tokenize_all())
                if (token.kind == lexer::TokenKind::Identifier)
                    names.push_back(token.lexeme);
        }
        std::ranges::sort(names);
        names.erase(std::ranges::unique(names).begin(), names.end());
    }

    /// @brief Lists the modules so that each comes after the ones it imports.
    void order_modules()
    {
        const auto order = module::resolve_module_order(graph_);
        if (!order) {
            const auto& [message, from, to] = order.error();
            const auto import =
                std::ranges::find_if(queue_, [&](const Import& i) {
                    return i.from == from && i.to == to;
                });
            diag_.report(diag::Code::M0002, message,
                         import != queue_.end() ? import->span
                                                : source::SourceSpan{},
                         "move what both need to a third module");
            return;
        }
        for (const std::string& name : *order) {
            if (name == kEntryModule)
                continue;
            out_.direct_imports[name] = graph_[name].imports;
            const auto& fids = out_.module_files[name];
            const bool all_foreign =
                !fids.empty() &&
                std::ranges::all_of(fids, [&](std::uint32_t id) {
                    return out_.foreign_files.contains(id);
                });
            out_.imports.push_back(sema::ImportedModule{
                .canonical_name = name,
                .programs = std::move(programs_[name]),
                .test_names = std::move(test_names_[name]),
                .is_foreign = all_foreign,
            });
        }
    }

    const module::ModuleSearchConfig& cfg_;
    support::Logger* logger_;
    diag::DiagnosticEngine& diag_;
    LoadedModules& out_;
    std::vector<Import> queue_; ///< Every import, in the order it was found.
    std::map<std::string, module::ModuleNode> graph_;
    /// Directories of the modules whose test files are compiled too.
    std::map<std::string, std::filesystem::path> test_directories_;
    std::map<std::string, std::vector<const ast::Program*>> programs_;
    /// Names in the test files of each module that is compiled without them.
    std::map<std::string, std::vector<std::string>> test_names_;
};

} // namespace

void load_imported_modules(const ast::Program& entry_prog,
                           const std::filesystem::path& entry_dir,
                           std::string_view std_override,
                           support::Logger* logger,
                           diag::DiagnosticEngine& diag, LoadedModules& out)
{
    const auto cfg = build_search_config(entry_dir, std_override);
    ModuleLoader(cfg, logger, diag, out).run(entry_prog);
}

void load_test_modules(std::span<const TestModule> tests,
                       const module::ModuleSearchConfig& cfg,
                       support::Logger* logger, diag::DiagnosticEngine& diag,
                       LoadedModules& out)
{
    ModuleLoader(cfg, logger, diag, out).run(tests);
}

} // namespace slang::driver
