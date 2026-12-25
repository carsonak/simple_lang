/// @file
/// @brief Finds, reads, and orders the modules that a program imports.

#include "module_loader.hpp"

#include "module_search.hpp"
#include "parsed_files.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <utility>

namespace slang::driver {

namespace {

/// Stands for the entry file in the graph of modules.
constexpr std::string_view kEntryModule = "__entry__";

/// Every file needs it: it declares the types known without an import, and `String`, which every
/// format string makes.
constexpr std::string_view kCoreModule = "std.core";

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
      : cfg_(cfg), logger_(logger), diag_(diag), out_(out) {}

  /// @brief Loads what the entry file needs, however indirectly.
  /// @param entry Parsed entry file.
  /// @param beside The other files of the program.
  void run(const ast::Program& entry, ProgramFiles beside) {
    module::ModuleNode root{.name = std::string(kEntryModule)};
    add_imports(root, entry);
    for (const auto& path : beside.shared) {
      auto file =
          parse_file(path, static_cast<std::uint32_t>(out_.buffers.size() + 1), diag_, logger_);
      if (!file) {
        diag_.report(diag::Code::M0001, std::move(file.error()), {.start = entry.span.start});
        continue;
      }
      out_.own.push_back(&file->tree->program);
      add_imports(root, file->tree->program);
      out_.buffers.push_back(std::move(file->text));
      out_.parsed.push_back(std::move(file->tree));
    }
    out_.names_elsewhere = std::move(beside.names_elsewhere);
    load_all(std::move(root));
  }

  /// @brief Loads modules with their test files, and what those need.
  /// @param tests Modules to test.
  void run(std::span<const TestModule> tests) {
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
  void load_all(module::ModuleNode root) {
    graph_[root.name] = std::move(root);
    // Loading a module adds its imports to the queue.
    // NOLINTNEXTLINE(modernize-loop-convert): it grows in the loop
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
  void add_imports(module::ModuleNode& node, const ast::Program& file) {
    for (const auto& import : file.imports) {
      std::string name;
      for (const std::string_view part : import.path) {
        if (!name.empty())
          name += '.';
        name += part;
      }
      node.imports.push_back(name);
      queue_.push_back(Import{.from = node.name, .to = std::move(name), .span = import.span});
    }
    if (node.name != kCoreModule && !std::ranges::contains(node.imports, kCoreModule)) {
      node.imports.emplace_back(kCoreModule);
      queue_.push_back(Import{
          .from = node.name, .to = std::string(kCoreModule), .span = {.start = file.span.start}});
    }
  }

  /// @brief Finds, reads, and parses the files of a module.
  /// @param import The import that needs it.
  void load(const Import& import) {
    module::ModuleNode node{.name = import.to};
    const auto fail = [&](std::string message) {
      diag_.report(diag::Code::M0001, std::move(message), import.span);
    };
    const auto tested = test_directories_.find(import.to);
    const bool with_tests = tested != test_directories_.end();
    const std::expected<std::filesystem::path, std::string> dir =
        with_tests ? tested->second : module::resolve_import_directory(import.to, cfg_);
    auto files = dir.and_then(
        [&](const std::filesystem::path& path) { return files_of_module(path, with_tests); });
    const bool foreign = !with_tests && dir && is_foreign(*dir, cfg_);
    if (files) {
      node.directory = *dir;
      node.files = *std::move(files);
    } else {
      fail(std::move(files.error()));
    }
    for (const auto& path : node.files) {
      const auto file_id = static_cast<std::uint32_t>(out_.buffers.size() + 1);
      auto file = foreign ? parse_foreign_file(path, file_id, diag_, logger_)
                          : parse_file(path, file_id, diag_, logger_);
      if (file)
        add_file(node, *std::move(file), foreign);
      else
        fail(std::move(file.error()));
    }
    if (!with_tests && !foreign && dir)
      read_test_names(import.to, *dir);
    graph_[import.to] = std::move(node);
  }

  /// @brief Lists the files of a module.
  /// @param folder Its folder.
  /// @param with_tests Whether its test files count.
  /// @return The files without a program's own, when the folder has several programs; or why it
  ///         cannot be read.
  static std::expected<std::vector<std::filesystem::path>, std::string>
  files_of_module(const std::filesystem::path& folder, bool with_tests) {
    auto files = module::discover_module_files(folder, with_tests);
    if (!files || !with_tests)
      return files;
    if (const auto programs = programs_in(folder); programs && programs->size() > 1)
      std::erase_if(*files,
                    [&](const auto& path) { return std::ranges::contains(*programs, path); });
    return files;
  }

  /// @brief Adds a file to what was loaded, and its imports to the queue.
  /// @param node Module that the file belongs to.
  /// @param file The parsed file.
  /// @param foreign Whether it belongs to `std` or a package.
  void add_file(module::ModuleNode& node, ParsedFile file, bool foreign) {
    const std::uint32_t file_id = file.text->file_id();
    const ast::Program& program = file.tree->program;
    if (foreign)
      out_.foreign_files.insert(file_id);
    out_.module_files[node.name].push_back(file_id);
    out_.buffers.push_back(std::move(file.text));
    out_.parsed.push_back(std::move(file.tree));
    programs_[node.name].push_back(&program);
    add_imports(node, program);
  }

  /// @brief Collects the names that the test files of a module write.
  /// @param module The module.
  /// @param dir Its directory.
  /// @note The files are only read and split into tokens: they are not compiled, and what is wrong
  ///       in them is reported when they are.
  void read_test_names(const std::string& module, const std::filesystem::path& dir) {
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
  void order_modules() {
    const auto order = module::resolve_module_order(graph_);
    if (!order) {
      const auto& [message, from, to] = order.error();
      const auto import = std::ranges::find_if(
          queue_, [&](const Import& i) { return i.from == from && i.to == to; });
      diag_.report(diag::Code::M0002, message,
                   import != queue_.end() ? import->span : source::SourceSpan{},
                   "move what both need to a third module");
      return;
    }
    for (const std::string& name : *order) {
      if (name == kEntryModule)
        continue;
      out_.direct_imports[name] = graph_[name].imports;
      const auto& fids = out_.module_files[name];
      const bool all_foreign = !fids.empty() && std::ranges::all_of(fids, [&](std::uint32_t id) {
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

void load_imported_modules(const ast::Program& entry_prog, ProgramFiles beside,
                           const std::filesystem::path& entry_dir, std::string_view std_override,
                           support::Logger* logger, diag::DiagnosticEngine& diag,
                           LoadedModules& out) {
  const auto cfg = build_search_config(entry_dir, std_override);
  ModuleLoader(cfg, logger, diag, out).run(entry_prog, std::move(beside));
}

void load_test_modules(std::span<const TestModule> tests, const module::ModuleSearchConfig& cfg,
                       support::Logger* logger, diag::DiagnosticEngine& diag, LoadedModules& out) {
  ModuleLoader(cfg, logger, diag, out).run(tests);
}

} // namespace slang::driver
