/// @file
/// @brief The compilation of one file, shared by `driver.cpp` and the files it is split over.

#ifndef SLANG_DRIVER_COMPILATION_HPP
#define SLANG_DRIVER_COMPILATION_HPP

#include "build_cache.hpp"
#include "module_loader.hpp"
#include "test_command.hpp"
#include "unit_compiler.hpp"

#include "slang/ast/fwd.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/driver/driver.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

#include <llvm/IR/Module.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::driver::detail {

/// @brief Compiles one file as far as the command asks.
class Compilation {
public:
  /// @brief Prepares the compilation of one file.
  /// @param options Parsed command line.
  /// @param buffer Entry file.
  /// @param out Receives what the command prints.
  /// @param err Receives errors and warnings.
  /// @param logger Receives trace messages.
  /// @param cache Where compiled modules are kept, and how many.
  Compilation(const DriverOptions& options, const source::SourceBuffer& buffer, std::ostream& out,
              std::ostream& err, support::Logger& logger, CacheSettings cache);

  /// @brief Runs every stage that the command needs.
  /// @return Exit status, as for Driver::run().
  int run();

  /// @brief `run`, without the last look at what `text` was given.
  /// @return Exit status.
  int run_stages();

private:
  /// @brief Tells whether the command is `build --emit=` @p e.
  /// @param e What to make.
  /// @return `true` when it is.
  [[nodiscard]] bool emits(Emit e) const;

  /// @brief Reports a build whose output would replace one of the sources read so far.
  /// @return The exit status, or nothing when the output may be written.
  std::optional<int> refuse_output_over_source();

  /// @brief Gives the stream for text that `--emit` names.
  /// @return The file of `-o`, or standard output; `-o -` also names it.
  std::ostream& text();

  /// @brief Writes out what is left of the text that `--emit` names.
  /// @return Exit status; 1 when the file or the output did not take all of it.
  int finish_text();

  /// @brief Writes an error that belongs to no place in the source.
  /// @param stage Stage that failed.
  /// @param message What went wrong.
  /// @return `1`, the exit status.
  int fail(std::string_view stage, std::string_view message);

  /// @brief Writes the errors and warnings found so far.
  /// @return `1` when there is an error among them, otherwise `0`.
  int report();

  /// @brief Says where to read more about the first error.
  ///
  /// Only for rules of the language: the pages about syntax and imports say little more than the
  /// message does.
  void suggest_explain();

  /// @brief Prints the tokens of the file.
  /// @return Exit status.
  int dump_tokens();

  /// @brief Builds and runs the tests that the command line names.
  /// @return Exit status.
  int test();

  /// @brief Writes an executable that runs the test whose index it is given.
  /// @param hir Checked modules.
  /// @param tests Tests, in the order of their index.
  /// @param exe Where to write it.
  /// @return Exit status.
  int build_tests(const hir::HirModule& hir, std::span<const TestCase> tests,
                  const std::filesystem::path& exe);

  /// @brief Checks the program.
  /// @param program Parsed entry file.
  /// @return The HIR, not usable when an error was reported.
  hir::HirModule analyze(const ast::Program& program);

  /// @brief Lowers the program to LLVM IR and prints, writes, or runs it.
  /// @param hir Checked program.
  /// @return Exit status.
  int generate(const hir::HirModule& hir);

  /// @brief Returns how to emit IR, as far as the command line says.
  codegen::EmitOptions emit_options() const;

  /// @brief Makes the optimised IR of the program.
  /// @param backend Owner of the LLVM context.
  /// @param hir Checked program.
  /// @param emit_opts What to emit.
  /// @return The IR, or null after reporting a fault.
  std::unique_ptr<llvm::Module> make_ir(codegen::LlvmBackendContext& backend,
                                        const hir::HirModule& hir,
                                        const codegen::EmitOptions& emit_opts);

  /// @brief Lists the library modules whose code the program contains.
  /// @param hir Checked program.
  /// @return Their canonical names.
  static std::set<std::string> libraries_of(const hir::HirModule& hir);

  /// @brief Says how to emit one library module.
  /// @param program How the program's own module is emitted.
  /// @param name Canonical name of the library module.
  /// @return The same options without an entry, for @p name.
  static codegen::EmitOptions library_options(codegen::EmitOptions program,
                                              const std::string& name);

  /// @brief Compiles one unit of the program to an object or to bitcode.
  /// @param hir Checked program.
  /// @param opts Which unit, and how.
  /// @param object Where to write it.
  /// @param thin Write bitcode for ThinLTO instead of machine code.
  /// @return Exit status.
  int compile_unit(const hir::HirModule& hir, const codegen::EmitOptions& opts,
                   const std::filesystem::path& object, bool thin);

  /// @brief Says how this build compiles units.
  /// @param thin Bitcode for ThinLTO instead of machine code.
  /// @return Level, sanitizer, and @p thin.
  UnitTarget unit_target(bool thin) const;

  /// @brief Finds or makes the object of each library module the program uses.
  /// @param hir Checked program.
  /// @param emit_opts How the program's own module is emitted.
  /// @param directory The cache.
  /// @param thin Bitcode for ThinLTO instead of machine code.
  /// @return The objects, or the exit status after a failure.
  std::expected<std::vector<std::filesystem::path>, int>
  library_objects(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
                  const std::filesystem::path& directory, bool thin);

  /// @brief Builds an executable from one object per module, taking the objects of library modules
  ///        from the cache when they are there.
  /// @param hir Checked program.
  /// @param emit_opts How to emit the program's own module.
  /// @param directory The cache.
  /// @param exe Where to write the executable.
  /// @return Exit status.
  int build_incrementally(const hir::HirModule& hir, codegen::EmitOptions emit_opts,
                          const std::filesystem::path& directory, const std::filesystem::path& exe);

  /// @brief Runs the program's own module in the JIT, with the objects of the library modules from
  ///        the cache.
  /// @param hir Checked program.
  /// @param emit_opts How to emit the program's own module.
  /// @param directory The cache.
  /// @return Exit status of the program.
  int run_with_objects(const hir::HirModule& hir, codegen::EmitOptions emit_opts,
                       const std::filesystem::path& directory);

  /// @brief Builds the program as build_incrementally() does and runs it in place of this process,
  ///        with this process's terminal.
  /// @param hir Checked program.
  /// @param emit_opts How to emit the program's own module, with its `main`.
  /// @param directory The cache, which keeps the executable for next time.
  /// @return Exit status, only when building or starting failed.
  int run_built(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
                const std::filesystem::path& directory);

  /// @brief Describes every option that changes the code of a module.
  /// @return One line, for ModuleKeys.
  std::string code_options() const;

  /// @brief Writes an object file and the `.slmod` beside it.
  /// @param hir Checked program.
  /// @param module Its LLVM IR.
  /// @return Exit status.
  int write_object(const hir::HirModule& hir, llvm::Module& module);

  /// @brief Writes an executable.
  /// @param module LLVM IR of the program.
  /// @param exe Where to write it.
  /// @return Exit status.
  int write_executable(llvm::Module& module, const std::filesystem::path& exe);

  /// @brief Links objects with the runtime into an executable.
  /// @param objects The program's objects.
  /// @param exe Where the executable goes.
  /// @return Exit status.
  int link(const std::vector<std::filesystem::path>& objects, const std::filesystem::path& exe);

  /// @brief Prints the sizes of the program's types and stack frames.
  ///
  /// LLVM knows a frame only once it has made machine code, so an object is made in a temporary
  /// directory and thrown away.
  /// @param hir Checked program.
  /// @param module LLVM IR of the program.
  /// @return Exit status.
  int write_layout(const hir::HirModule& hir, llvm::Module& module);

  /// @brief Runs the program inside this process.
  /// @param backend Owner of the LLVM context.
  /// @param module LLVM IR of the program.
  /// @param objects Machine code of other modules that it calls.
  /// @return Exit status of the program.
  int execute(codegen::LlvmBackendContext& backend, std::unique_ptr<llvm::Module> module,
              std::span<const std::filesystem::path> objects = {});

  const DriverOptions& options_;       ///< Parsed command line.
  const source::SourceBuffer& buffer_; ///< Entry file.
  std::ostream& out_;                  ///< What the command prints.
  std::ostream& err_;                  ///< Errors and warnings.
  support::Logger& logger_;            ///< Trace messages.
  CacheSettings cache_;                ///< Where compiled modules are kept.
  std::ofstream file_out_;             ///< The file of `-o` for text, once opened.
  diag::DiagnosticEngine diags_;       ///< Errors and warnings found so far.
  LoadedModules modules_;              ///< Imported modules, once loaded.
};

} // namespace slang::driver::detail

#endif // SLANG_DRIVER_COMPILATION_HPP
