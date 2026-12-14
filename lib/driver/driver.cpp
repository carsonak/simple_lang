/// @file
/// @brief Implementation of slang::driver::Driver and CLI argument parsing.

#include "slang/driver/driver.hpp"

#include <format>
#include <fstream>
#include <iterator>
#include <utility>

#include "slang/ast/ast_printer.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/parser/parser.hpp"
#include "slang/sema/sema.hpp"

namespace slang::driver {

namespace {

/// @brief Extracts the value for a CLI option supporting both `--flag=val` and `--flag val`.
/// @param argc Total argument count.
/// @param argv Argument vector.
/// @param idx Current argument index (incremented if consuming the next argv slot).
/// @param arg Current argument view.
/// @param prefix Canonical option prefix (e.g., `"--log-level"`).
/// @return Option value string on success, or an error message if missing.
std::expected<std::string, std::string>
consume_flag_value(int argc, const char* const* argv, int& idx,
                   std::string_view arg, std::string_view prefix)
{
    if (arg.size() > prefix.size() && arg[prefix.size()] == '=')
        return std::string(arg.substr(prefix.size() + 1));
    if (idx + 1 < argc)
        return std::string(argv[++idx]);
    return std::unexpected(std::format("missing value for '{}'", prefix));
}

/// @brief Reads an entire file into memory in binary mode without throwing exceptions.
/// @param path Filesystem path to open.
/// @return File contents on success, or a descriptive error message.
std::expected<std::string, std::string> read_file_contents(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::unexpected(std::format("failed to open '{}'", path));

    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    if (file.bad())
        return std::unexpected(std::format("failed to read '{}'", path));
    return content;
}

} // namespace

std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv)
{
    DriverOptions opts;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
        } else if (arg == "--emit-comments") {
            opts.emit_comments = true;
        } else if (arg == "--dump-tokens") {
            opts.dump_tokens = true;
        } else if (arg == "--no-tokens") {
            opts.dump_tokens = false;
        } else if (arg == "--dump-ast") {
            opts.dump_ast = true;
            opts.dump_tokens = false;
        } else if (arg == "--emit-hir") {
            opts.emit_hir = true;
            opts.dump_tokens = false;
        } else if (arg == "--log-level" || arg.starts_with("--log-level=")) {
            auto val = consume_flag_value(argc, argv, i, arg, "--log-level");
            if (!val)
                return std::unexpected(val.error());
            auto lvl = support::parse_log_level(*val);
            if (!lvl)
                return std::unexpected(lvl.error());
            opts.log_level = *lvl;
        } else if (arg == "--log-filter" || arg.starts_with("--log-filter=")) {
            auto val = consume_flag_value(argc, argv, i, arg, "--log-filter");
            if (!val)
                return std::unexpected(val.error());
            auto cat = support::parse_log_filter(*val);
            if (!cat)
                return std::unexpected(cat.error());
            opts.log_categories = *cat;
        } else if (arg.starts_with('-')) {
            return std::unexpected(std::format("unknown option '{}'", arg));
        } else {
            opts.input_files.emplace_back(arg);
        }
    }
    return opts;
}

void print_usage(std::ostream& out, std::string_view program_name)
{
    out << "Usage: " << program_name << " [options] [files...]\n\n"
        << "Options:\n"
        << "  -h, --help                Show this help message\n"
        << "  --emit-comments           Preserve comment tokens in output\n"
        << "  --dump-tokens             Dump lexical tokens to stdout\n"
        << "  --no-tokens               Suppress token dump on stdout\n"
        << "  --dump-ast                Parse source and print AST\n"
        << "  --emit-hir                Analyze source and emit Typed HIR\n"
        << "  --log-level=<lvl>         trace|debug|info|warn|error|off\n"
        << "  --log-filter=<cats>       Comma-separated: driver,source,lexer,parser,sema,hir,module,bigint,codegen,runtime,all\n";
}

Driver::Driver(DriverOptions options) : options_(std::move(options)) {}

int Driver::run_buffer(const source::SourceBuffer& buffer, std::ostream& out,
                       std::ostream& err, support::Logger& logger) const
{
    diag::DiagnosticEngine diags;

    if (options_.dump_ast || options_.emit_hir) {
        parser::Parser p(buffer, diags, &logger);
        auto parsed = p.parse_program();
        if (options_.dump_ast && !diags.has_errors())
            ast::print_ast(parsed.program, out);
        if (options_.emit_hir && !diags.has_errors()) {
            sema::SemanticAnalyzer analyzer(diags, &logger);
            auto hir_mod = analyzer.analyze(buffer.name(), parsed.program);
            if (!diags.has_errors())
                hir::print_hir(hir_mod, out);
        }
        for (const auto& d : diags.diagnostics())
            diag::render_diagnostic(d, buffer, err, 1);
        return diags.has_errors() ? 1 : 0;
    }

    lexer::Lexer lex(buffer, diags, &logger,
                     lexer::LexerOptions{.emit_comments = options_.emit_comments});
    const auto tokens = lex.tokenize_all();

    for (const auto& d : diags.diagnostics())
        diag::render_diagnostic(d, buffer, err, 1);

    if (diags.has_errors())
        return 1;

    if (options_.dump_tokens) {
        for (const auto& tok : tokens) {
            if (tok.kind == lexer::TokenKind::EndOfFile)
                continue;
            out << lexer::format_token(tok) << '\n';
        }
    }
    return 0;
}

int Driver::run_interactive(std::istream& in, std::ostream& out,
                            std::ostream& err, support::Logger& logger) const
{
    std::string pending;
    std::size_t session_id = 1;
    bool exit_code = false;

    while (!exit_code) {
        out << (pending.empty() ? "> " : "... ") << std::flush;
        std::string line;
        if (!std::getline(in, line)) {
            if (!pending.empty()) {
                const source::SourceBuffer buf("<stdin>", pending);
                return run_buffer(buf, out, err, logger);
            }
            break;
        }

        if (pending.empty() && line == "exit")
            break;

        if (!pending.empty())
            pending.push_back('\n');
        pending += line;

        const source::SourceBuffer buf(
            std::format("<stdin:{}>", session_id), pending);
        diag::DiagnosticEngine diags;
        lexer::Lexer lex(buf, diags, &logger,
                         lexer::LexerOptions{
                             .emit_comments = options_.emit_comments});
        const auto tokens = lex.tokenize_all();

        // If the only error is an unclosed block comment, keep accumulating lines
        // under the `... ` continuation prompt until closed or EOF.
        if (lex.has_unclosed_block_comment() && diags.error_count() == 1)
            continue;

        for (const auto& d : diags.diagnostics())
            diag::render_diagnostic(d, buf, err, 1);

        if (!diags.has_errors() && options_.dump_tokens) {
            for (const auto& tok : tokens) {
                if (tok.kind == lexer::TokenKind::EndOfFile)
                    continue;
                out << lexer::format_token(tok) << '\n';
            }
        }

        pending.clear();
        ++session_id;
    }

    return 0;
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

    if (options_.show_help) {
        print_usage(out, "slangc");
        return 0;
    }

    if (options_.input_files.empty()) {
        if (options_.interactive)
            return run_interactive(in, out, err, logger);

        std::string content((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
        const source::SourceBuffer buf("<stdin>", std::move(content));
        return run_buffer(buf, out, err, logger);
    }

    int status = 0;
    for (const auto& path : options_.input_files) {
        logger.info(support::LogCategory::Driver,
                    std::format("processing '{}'", path));
        auto content = read_file_contents(path);
        if (!content) {
            err << "error: " << content.error() << '\n';
            status = 1;
            continue;
        }
        const source::SourceBuffer buf(path, std::move(*content));
        if (run_buffer(buf, out, err, logger) != 0)
            status = 1;
    }
    return status;
}

} // namespace slang::driver
