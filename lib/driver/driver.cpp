/// @file
/// @brief Runs the commands of `slangc` from source text to result.

#include "slang/driver/driver.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <unistd.h>

#include <cerrno>
#include <cstring>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <system_error>
#include <utility>
#include <variant>

#include "build_cache.hpp"
#include "compilation.hpp"
#include "build_profile.hpp"
#include "module_loader.hpp"
#include "test_command.hpp"
#include "unit_compiler.hpp"
#include "slang/ast/ast_printer.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/layout_report.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/target_cpu.hpp"
#include "slang/codegen/thin_lto.hpp"
#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/driver/repl.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/module/slmod_io.hpp"
#include "slang/parser/parser.hpp"
#include "slang/runtime/runtime_abi.h"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/format.hpp"

namespace slang::driver {

using diag::Code;

namespace {

/// @brief Finds the program of the project around the current directory.
/// @return `main.sl` in the entry directory that `slang.toml` names, or why
///         there is none.
std::expected<std::string, std::string> project_entry_file()
{
    const auto cfg = build_search_config({}, {});
    std::error_code ec;
    if (!std::filesystem::exists(cfg.project_root / "slang.toml", ec))
        return std::unexpected(
            "no input file, and no slang.toml here or in a directory above");
    const auto file = cfg.project_root / cfg.manifest.entry / "main.sl";
    if (!std::filesystem::exists(file, ec))
        return std::unexpected(support::format(
            "no input file, and '{}' does not exist", file.string()));
    return file.string();
}

} // namespace

using detail::Compilation;

Driver::Driver(DriverOptions options) : options_(std::move(options)) {}

std::expected<void, std::string> Driver::settings_from_project()
{
    const std::filesystem::path dir =
        options_.input_files.empty() || options_.command == Command::Test
            ? std::filesystem::path()
            : std::filesystem::path(options_.input_files.front()).parent_path();
    const auto cfg = build_search_config(dir, options_.std_path);
    std::error_code ec;
    const auto toml = cfg.project_root / "slang.toml";
    if (cfg.project_root.empty() || !std::filesystem::exists(toml, ec))
        return apply_build_settings(options_, nullptr);
    // Read again here, so that a mistake in it is reported.
    auto manifest = module::load_manifest_file(toml);
    if (!manifest)
        return std::unexpected(manifest.error());
    return apply_build_settings(options_, &*manifest);
}

int Driver::run(std::istream& in, std::ostream& out, std::ostream& err,
                std::ostream* log_sink)
{
    support::Logger logger(
        support::LoggerConfig{
            .level = options_.log_level,
            .categories = options_.log_categories,
        },
        log_sink != nullptr ? log_sink : &err);

    support::ScopedPhaseTimer total_timer(&logger, support::LogCategory::Driver,
                                          "driver_run");

    if (options_.command == Command::Help) {
        print_usage(out, options_.help_topic);
        return 0;
    }
    if (options_.command == Command::Version) {
        out << version_text() << '\n';
        return 0;
    }
    if (options_.command == Command::Explain)
        return diag::explain_codes(options_.input_files, out, err);
    if (auto applied = settings_from_project(); !applied) {
        err << "error: " << applied.error() << '\n';
        return 2;
    }
    if (auto target = select_code_target(options_); !target) {
        err << "error: " << target.error() << '\n';
        return 2;
    }
    // Read once, before anything is compiled, so that a wrong limit is
    // reported even when the cache is not needed.
    const std::filesystem::path first_dir =
        options_.input_files.empty() || options_.command == Command::Test
            ? std::filesystem::path()
            : std::filesystem::path(options_.input_files.front()).parent_path();
    auto cache = cache_settings(options_.cache_dir, options_.cache_limit,
                                build_search_config(first_dir, options_.std_path));
    if (!cache) {
        err << "error: " << cache.error() << '\n';
        return 1;
    }
    if (options_.command == Command::Cache)
        return cache_command(*cache, options_.cache_clean, options_.cache_trim, out, err);
    if (options_.command == Command::Repl) {
        ReplSession repl(&logger);
        return repl.run(in, out, err);
    }

    if (options_.command == Command::Test) {
        const source::SourceBuffer none("", "");
        return Compilation(options_, none, out, err, logger, *cache).run();
    }

    std::vector<std::string> files = options_.input_files;
    if (files.empty()) {
        auto entry = project_entry_file();
        if (!entry) {
            err << "error: " << entry.error() << '\n';
            return 1;
        }
        files.push_back(*std::move(entry));
    }

    int status = 0;
    for (const auto& path : files) {
        logger.info(support::LogCategory::Driver,
                    support::format("processing '{}'", path));
        std::expected<std::string, std::string> content;
        if (path == "-") {
            content = std::string(std::istreambuf_iterator<char>(in),
                                  std::istreambuf_iterator<char>());
        } else {
            content = read_file_contents(path);
        }
        if (!content) {
            err << "error: " << content.error() << '\n';
            status = 1;
            continue;
        }
        const source::SourceBuffer buffer(path == "-" ? "<stdin>" : path,
                                          std::move(*content));
        const int result =
            Compilation(options_, buffer, out, err, logger, *cache).run();
        if (result != 0)
            status = result;
    }
    return status;
}

} // namespace slang::driver
