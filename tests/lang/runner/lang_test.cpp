/// @file
/// @brief Finds, reads, and runs language tests.

#include "lang_test.hpp"
#include "batch_worker.hpp"
#include "text.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <system_error>
#include <utility>

#include "slang/support/process.hpp"

namespace slang::lang_test {

namespace fs = std::filesystem;
using support::ProcessRequest;
using support::ProcessResult;
using detail::doc_comments;
using detail::lines;
using detail::to_number;
using detail::trim;
using detail::words;

namespace {

/// @brief Returns what a test shows according to its name.
/// @param name File name without `.sl`, or directory name.
/// @return The kind, or `std::nullopt` when the name does not say.
std::optional<Kind> kind_of(std::string_view name)
{
    constexpr std::array<std::pair<std::string_view, Kind>, 5> kKinds{{
        {".ok", Kind::Ok},
        {".reject", Kind::Reject},
        {".trap", Kind::Trap},
        {".run", Kind::Run},
        {".ir", Kind::Ir},
    }};
    for (const auto& [ending, kind] : kKinds) {
        if (name.ends_with(ending))
            return kind;
    }
    return std::nullopt;
}

/// @brief Applies a line `//@ key: value` to a test.
/// @param text What follows `//@`.
/// @param test Test to change.
/// @return Nothing, or what is wrong with the line.
std::expected<void, std::string> read_header(std::string_view text,
                                             LangTest& test)
{
    const std::size_t colon = text.find(':');
    const std::vector<std::string> key = words(text.substr(0, colon));
    if (colon == std::string_view::npos || key.size() != 1)
        return std::unexpected("expected '//@ key: value'");
    const std::vector<std::string> values = words(text.substr(colon + 1));
    if (values.empty())
        return std::unexpected(std::format("'{}' has no value", key[0]));

    const auto number = [&](auto use) -> std::expected<void, std::string> {
        const auto value = to_number(values[0]);
        if (!value || values.size() != 1)
            return std::unexpected(std::format("'{}' needs one number", key[0]));
        use(*value);
        return {};
    };
    if (key[0] == "rule") {
        test.rules.insert(test.rules.end(), values.begin(), values.end());
    } else if (key[0] == "args") {
        test.args = values;
    } else if (key[0] == "flags") {
        test.flags = values;
    } else if (key[0] == "stdin") {
        test.input = test.entry.parent_path() / values[0];
        if (!fs::exists(test.input))
            return std::unexpected(std::format("no file '{}'", values[0]));
    } else if (key[0] == "trap") {
        if (test.kind != Kind::Trap)
            return std::unexpected("'trap' is for x.trap.sl");
        test.trap = values[0];
    } else if (key[0] == "exit") {
        if (test.kind != Kind::Run)
            return std::unexpected("'exit' is for x.run.sl");
        return number([&test](int n) { test.exit_status = n; });
    } else if (key[0] == "timeout") {
        return number([&test](int n) { test.timeout = std::chrono::seconds(n); });
    } else if (key[0] == "matrix") {
        if (test.kind != Kind::Run && test.kind != Kind::Trap)
            return std::unexpected("'matrix' is for x.run.sl and x.trap.sl");
        return add_matrix_line(values, test.matrix);
    } else {
        return std::unexpected(std::format("unknown key '{}'", key[0]));
    }
    return {};
}

/// @brief Reads the marks and the header lines of one file.
/// @param file File to read.
/// @param name Its name relative to the test.
/// @param test Test to extend.
/// @return Nothing, or what is wrong, with the line.
std::expected<void, std::string> read_marks(const fs::path& file,
                                            const std::string& name,
                                            LangTest& test)
{
    const std::string text = read_file(file);
    std::size_t number = 0;
    for (const std::string_view line : lines(text)) {
        ++number;
        const auto fail = [&](std::string_view what) {
            return std::unexpected(
                std::format("{}:{}: {}", file.string(), number, what));
        };
        if (line.starts_with("//@")) {
            if (auto res = read_header(line.substr(3), test); !res)
                return fail(res.error());
        }
        const std::size_t mark = line.find("//~");
        if (mark == std::string_view::npos)
            continue;
        if (test.kind != Kind::Reject)
            return fail("'//~' is for x.reject.sl");
        std::string_view rest = line.substr(mark + 3);
        std::size_t up = 0;
        while (rest.starts_with('^')) {
            rest.remove_prefix(1);
            ++up;
        }
        const std::vector<std::string> codes = words(rest);
        if (codes.empty() || up >= number)
            return fail("'//~' needs a code and a line to belong to");
        for (const std::string& code : codes)
            test.expected.push_back(
                {.file = name, .line = number - up, .code = code});
    }
    return {};
}

/// @brief A directory that is removed with its scope.
class TempDir {
public:
    TempDir()
    {
        static std::atomic<unsigned> counter{0};
        path_ = fs::temp_directory_path() /
                std::format("slang_lang_test_{}_{}", ::getpid(), counter++);
        std::error_code ec;
        fs::create_directories(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }

    /// @brief Returns where the directory is.
    /// @return Absolute path.
    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// @brief Adds the first lines of an output to a report.
/// @param name What was printed, e.g. `stderr`.
/// @param text The output.
/// @param report Report to extend.
void quote(std::string_view name, std::string_view text,
           std::vector<std::string>& report)
{
    constexpr std::size_t kMostLines = 20;
    const auto all = lines(text);
    if (all.empty())
        return;
    report.push_back(std::format("{}:", name));
    for (const std::string_view line : std::span(all).first(std::min(all.size(), kMostLines)))
        report.push_back(std::format("  {}", line));
    if (all.size() > kMostLines)
        report.push_back(std::format("  ... {} more lines", all.size() - kMostLines));
}

/// @brief Reads a line `file:line:col: error[S0041]: text`.
/// @param line Line that the compiler printed.
/// @param root Directory that file names are made relative to.
/// @return The finding, or `std::nullopt` for a line of another form.
std::optional<Finding> read_finding(std::string_view line, const fs::path& root)
{
    const std::size_t open = line.find('[');
    const std::size_t close = line.find("]: ", open);
    if (close == std::string_view::npos)
        return std::nullopt;
    const std::string_view code = line.substr(open + 1, close - open - 1);
    // file:line:col: error
    std::string_view place = line.substr(0, open);
    place = place.substr(0, place.rfind(": "));
    const std::size_t column = place.rfind(':');
    if (column == std::string_view::npos || column == 0)
        return std::nullopt;
    const std::size_t row = place.rfind(':', column - 1);
    if (row == std::string_view::npos)
        return std::nullopt;
    const auto number = to_number(place.substr(row + 1, column - row - 1));
    if (!number)
        return std::nullopt;
    return Finding{
        .file = fs::path(place.substr(0, row)).lexically_relative(root).string(),
        .line = static_cast<std::size_t>(*number),
        .code = std::string(code),
    };
}

/// @brief One run of a test, with what it needs and what went wrong.
class Run {
public:
    /// @brief Prepares a test.
    /// @param test Test to run.
    /// @param tools Programs it needs.
    Run(const LangTest& test, const Tools& tools) : test_(test), tools_(tools)
    {
        if (test_.source.empty())
            return;
        test_.entry = dir_.path() /
                      (test_.is_test_files ? "example_test.sl" : "example.sl");
        if (!test_.files.empty()) {
            test_.entry.replace_filename("main.sl");
            test_.files.push_back({.name = "slang.toml",
                                   .source = "[package]\nname = \"example\"\n"});
        }
        for (const ExampleFile& file : test_.files) {
            const fs::path path = dir_.path() / file.name;
            std::error_code ec;
            fs::create_directories(path.parent_path(), ec);
            std::ofstream(path, std::ios::binary) << file.source;
        }
        std::ofstream(test_.entry, std::ios::binary) << test_.source;
    }

    /// @brief Runs the test.
    /// @return What went wrong.
    std::vector<std::string> operator()();

private:
    /// @brief Starts a process in the temporary directory.
    /// @param args Program and arguments.
    /// @param input Standard input.
    /// @param changes Changes of its environment.
    /// @param how How a program of the test is run, for the report; empty for
    ///            a tool.
    /// @return How it ended; `std::nullopt` when it could not run to its end.
    std::optional<ProcessResult> start(std::vector<std::string> args,
                                       std::string input = {},
                                       std::vector<std::string> changes = {},
                                       std::string_view how = {});

    /// @brief Reports what kept a process from running to its end.
    /// @param result How it ended, or why it could not be started.
    /// @param how As for start().
    /// @return The result when it did run to its end.
    std::optional<ProcessResult>
    completed(std::expected<ProcessResult, std::string> result,
              std::string_view how = {});

    /// @brief Starts the compiler.
    /// @param command Command, e.g. `check`, and its own options.
    /// @return As for start().
    std::optional<ProcessResult> compile(std::vector<std::string> command);

    /// @brief Tells whether a code reports a function, type, constant,
    ///        parameter or field that is never used.
    /// @param code A code, such as `W0006`.
    /// @return `true` for `W0006`, `W0007` and `W0008`.
    static bool is_unused_item(std::string_view code);

    /// @brief Tells whether the test is about names that are never used.
    /// @return `true` when it expects one of the codes of is_unused_item(),
    ///         or tests one of the rules about them.
    [[nodiscard]] bool expects_unused() const;

    /// @brief Leaves out the warnings about unused names of a test that is
    ///        about something else.
    /// @param err What the compiler wrote, one diagnostic per line.
    /// @return The other lines.
    [[nodiscard]] std::string other_than_unused(std::string_view err) const;

    /// @brief Checks that the compiler gives exactly the expected codes.
    /// @param result How the compiler ended.
    void compare_findings(const ProcessResult& result);

    /// @brief Compiles the test files of a project, and runs their tests.
    void run_test_files();

    void accept();

    void reject();

    /// @brief Checks that the message printed for the page's code is one the
    ///        page gives.
    /// @param err What the compiler or the program printed.
    /// @param mark What precedes the message, such as `[S0010]: `.
    void compare_messages(std::string_view err, std::string_view mark);

    void check_ir();

    /// @brief Runs the program in the compiler's own process, as an optimised
    ///        executable, and with each setting of its matrix. It must always
    ///        behave as expected.
    void execute();

    /// @brief Runs the program in the compiler's own process.
    /// @param input Standard input.
    void execute_in_compiler(const std::string& input);

    /// @brief Runs the program as an executable.
    /// @param setting Level to build it with, and variables to set.
    /// @param in_matrix Whether the setting is one of the matrix; otherwise the
    ///                  program gets the environment of the runner.
    /// @param input Standard input.
    void execute_built(const Setting& setting, bool in_matrix,
                       const std::string& input);

    /// @brief Builds the program, once for each level.
    /// @param level Level to optimise with.
    /// @return The executable; empty when it could not be built.
    const fs::path& executable(int level);

    /// @brief Returns the level that a program is really built with.
    /// @param wanted Level that the runner or the matrix asks for.
    /// @return That of the test's own `flags:` if it has one, a low one with a
    ///         sanitizer, or else @p wanted.
    [[nodiscard]] int level_for(int wanted) const;

    /// @brief Compares what a program did with what it should do.
    /// @param how How it was run, for the report.
    /// @param result How it ended.
    void compare_behaviour(std::string_view how, const ProcessResult& result);

    /// @brief Compares the output with `x.out`, or rewrites that file.
    /// @param out What the program printed.
    /// @param wrong Receives the differences.
    void compare_output(const std::string& out, std::vector<std::string>& wrong);

    /// @brief Reports the first line in which two texts differ.
    /// @param out What the program printed.
    /// @param want What it should print.
    /// @param wrong Receives the difference.
    static void compare_lines(const std::string& out, const std::string& want,
                              std::vector<std::string>& wrong);

    LangTest test_;
    const Tools& tools_;
    TempDir dir_;
    std::vector<std::string> report_;
    std::map<int, fs::path> executables_; ///< Built so far, by level.
    bool ran_too_long_ = false; ///< A process reached the time limit.
    bool behaved_wrongly_ = false; ///< A run has been reported in full.
    bool has_blessed_ = false;  ///< `x.out` has been rewritten.
};

std::vector<std::string> Run::operator()()
{
    switch (test_.kind) {
    case Kind::Ok: accept(); break;
    case Kind::Reject: reject(); break;
    case Kind::Ir: check_ir(); break;
    case Kind::Trap:
    case Kind::Run: execute(); break;
    }
    return std::move(report_);
}

std::optional<ProcessResult> Run::start(std::vector<std::string> args,
                                        std::string input,
                                        std::vector<std::string> changes,
                                        std::string_view how)
{
    return completed(support::run_process(ProcessRequest{
                         .args = std::move(args),
                         .input = std::move(input),
                         .directory = dir_.path(),
                         .environment = std::move(changes),
                         .timeout = test_.timeout,
                     }),
                     how);
}

std::optional<ProcessResult>
Run::completed(std::expected<ProcessResult, std::string> result,
               std::string_view how)
{
    if (!result) {
        report_.push_back(result.error());
        return std::nullopt;
    }
    if (result->timed_out) {
        ran_too_long_ = true;
        report_.push_back(std::format("{}{}ran for more than {} s", how,
                                      how.empty() ? "" : ": ",
                                      test_.timeout.count()));
        quote("stderr", result->err, report_);
        return std::nullopt;
    }
    return *std::move(result);
}

std::optional<ProcessResult> Run::compile(std::vector<std::string> command)
{
    // A test of another rule may declare what it does not use.
    if (command.front() == "build" && !expects_unused())
        command.push_back("--allow-unused");
    command.insert(command.begin(), tools_.slangc.string());
    command.insert(command.end(), test_.flags.begin(), test_.flags.end());
    command.push_back("--error-format=short");
    command.push_back(test_.entry.string());
    if (tools_.worker != nullptr && command.size() > 1 &&
        (command[1] == "check" || command[1] == "build")) {
        return completed(
            tools_.worker->run(command, dir_.path(), test_.timeout));
    }
    return start(std::move(command));
}

bool Run::is_unused_item(std::string_view code)
{
    return code == "W0006" || code == "W0007" || code == "W0008";
}

bool Run::expects_unused() const
{
    return std::ranges::any_of(test_.expected,
                               [](const Finding& f) {
                                   return is_unused_item(f.code);
                               }) ||
           std::ranges::any_of(test_.rules, [](const std::string& rule) {
               return rule.starts_with("warn.unused_");
           });
}

std::string Run::other_than_unused(std::string_view err) const
{
    if (expects_unused())
        return std::string(err);
    std::string kept;
    for (const std::string_view line : lines(err)) {
        if (std::ranges::any_of(std::array{"W0006", "W0007", "W0008"},
                                [line](std::string_view code) {
                                    return line.contains(std::format(
                                        "warning[{}]", code));
                                }))
            continue;
        kept += line;
        kept += '\n';
    }
    return kept;
}

void Run::compare_findings(const ProcessResult& result)
{
    std::multiset<Finding> expected(test_.expected.begin(),
                                    test_.expected.end());
    const fs::path root = test_.entry.parent_path();
    for (const std::string_view line : lines(result.err)) {
        // A message speaks the language of the source: no token kinds and
        // no mangled names.
        // The lexer's messages (L codes) quote the source as it is.
        for (const std::string_view inner : {"SYM_", "OP_", "KW_", "__"})
            if (line.contains(inner) && !line.contains("error[L"))
                report_.push_back(std::format("internal name: {}", line));
        const auto finding = read_finding(line, root);
        if (finding && is_unused_item(finding->code) && !expects_unused())
            continue;
        auto it = finding ? expected.find(*finding) : expected.end();
        if (finding && it == expected.end())
            it = expected.find({.file = {}, .line = 0, .code = finding->code});
        if (it != expected.end())
            expected.erase(it);
        else
            report_.push_back(std::format("unexpected: {}", line));
    }
    for (const Finding& f : expected)
        report_.push_back(std::format("missing: {}:{}: {}", f.file, f.line,
                                      f.code));
    const int status = test_.expected.empty() ? 0 : 1;
    if (result.signal != 0 || result.status != status) {
        report_.push_back(std::format("the compiler ended with {}, not {}",
                                      result.describe(), status));
    }
}

void Run::run_test_files()
{
    test_.entry = test_.entry.parent_path();
    std::vector<std::string> command{"test"};
    if (!tools_.sanitizer.empty())
        command.push_back(tools_.sanitizer);
    const auto result = compile(std::move(command));
    if (!result)
        return;
    test_.entry /= "main.sl";
    compare_findings(*result);
    if (!report_.empty())
        quote("stdout", result->out, report_);
}

void Run::accept()
{
    if (test_.is_test_files)
        return run_test_files();
    // Up to the IR, which LLVM's verifier checks.
    if (const auto result = compile({"build", "--emit=ir"}))
        compare_findings(*result);
}

void Run::reject()
{
    if (test_.is_test_files)
        return run_test_files();
    const auto result = compile({"check"});
    if (!result)
        return;
    compare_findings(*result);
    compare_messages(result->err, std::format("[{}]: ", test_.message_code));
    if (!result->out.empty())
        quote("stdout", result->out, report_);
}

void Run::compare_messages(std::string_view err, std::string_view mark)
{
    if (test_.messages.empty())
        return;
    for (const std::string_view line : lines(err)) {
        const std::size_t at = line.find(mark);
        if (at == std::string_view::npos)
            continue;
        const std::string_view message = line.substr(at + mark.size());
        if (std::ranges::none_of(test_.messages, [&](const std::string& p) {
                return message_matches(p, message);
            }))
            report_.push_back(std::format(
                "the message '{}' is not in the page's Message section", message));
        return;
    }
}

void Run::check_ir()
{
    const auto result = compile({"build", "--emit=ir"});
    if (!result)
        return;
    compare_findings(*result);
    if (!report_.empty())
        return;
    const auto check = start(
        {tools_.filecheck.string(), test_.entry.string()}, result->out);
    if (check && !check->succeeded())
        quote("FileCheck", check->err, report_);
}

void Run::execute()
{
    const std::string input =
        test_.input.empty() ? std::string{} : read_file(test_.input);
    // With a sanitizer only programs built with it are of interest.
    if (tools_.sanitizer.empty())
        execute_in_compiler(input);
    // What fails without a matrix needs no second report; with one, it helps
    // to know which settings fail.
    if (ran_too_long_ || (!report_.empty() && test_.matrix.empty()))
        return;
    execute_built({.level = level_for(3)}, false, input);

    std::set<Setting> done;
    for (Setting setting : test_.matrix) {
        if (ran_too_long_)
            return;
        setting.level = level_for(setting.level);
        if (done.insert(setting).second)
            execute_built(setting, true, input);
    }
}

void Run::execute_in_compiler(const std::string& input)
{
    std::vector<std::string> run{tools_.slangc.string(), "run"};
    run.insert(run.end(), test_.flags.begin(), test_.flags.end());
    run.insert(run.end(),
               {"--error-format=short", test_.entry.string(), "--"});
    run.insert(run.end(), test_.args.begin(), test_.args.end());
    if (const auto result = start(run, input, {}, "slangc run"))
        compare_behaviour("slangc run", *result);
}

int Run::level_for(int wanted) const
{
    for (const std::string& flag : test_.flags) {
        if (flag.starts_with("-O") && flag.size() == 3)
            return flag.back() - '0';
    }
    // Few optimizations, so that the accesses to check are still there.
    return tools_.sanitizer.empty() ? wanted : 1;
}

const fs::path& Run::executable(int level)
{
    const auto [at, is_new] = executables_.try_emplace(level);
    if (!is_new)
        return at->second;
    const fs::path exe = dir_.path() / std::format("program{}", level);
    std::vector<std::string> command{"build", "-o", exe.string(),
                                     std::format("-O{}", level)};
    if (!tools_.sanitizer.empty())
        command.push_back(tools_.sanitizer);
    // Arithmetic that does not fit wraps in an optimised build, unless told.
    if (test_.kind == Kind::Trap)
        command.push_back("--overflow-checks");
    const auto built = compile(std::move(command));
    if (!built)
        return at->second;
    if (!built->succeeded() || !other_than_unused(built->err).empty()) {
        report_.push_back(std::format("slangc build -O{} ended with {}", level,
                                      built->describe()));
        quote("stderr", built->err, report_);
        return at->second;
    }
    return at->second = exe;
}

void Run::execute_built(const Setting& setting, bool in_matrix,
                        const std::string& input)
{
    const fs::path& exe = executable(setting.level);
    if (exe.empty())
        return;
    std::string how = std::format("built with -O{}", setting.level);
    if (!tools_.sanitizer.empty())
        how += " " + tools_.sanitizer;
    if (in_matrix && setting != Setting{.level = setting.level})
        how += ", " + describe(setting);
    std::vector<std::string> program{exe.string()};
    program.insert(program.end(), test_.args.begin(), test_.args.end());
    if (const auto result =
            start(program, input,
                  in_matrix ? environment(setting) : std::vector<std::string>{},
                  how))
        compare_behaviour(how, *result);
}

void Run::compare_behaviour(std::string_view how, const ProcessResult& result)
{
    std::vector<std::string> wrong;
    if (test_.kind == Kind::Trap) {
        const std::string panic = std::format("panic[{}]: ", test_.trap);
        if (result.signal != SIGABRT)
            wrong.push_back(std::format("ended with {}, not a trap",
                                        result.describe()));
        else if (std::ranges::none_of(lines(result.err),
                                      [&panic](std::string_view line) {
                                          return line.starts_with(panic);
                                      }))
            wrong.push_back(std::format("did not trap with {}", test_.trap));
        else
            compare_messages(result.err, std::format("panic[{}]: ", test_.trap));
    } else {
        if (result.signal != 0 || result.status != test_.exit_status)
            wrong.push_back(std::format("ended with {}, not {}",
                                        result.describe(),
                                        test_.exit_status));
        compare_output(result.out, wrong);
    }
    if (wrong.empty())
        return;
    // One line is enough for each further setting of a matrix.
    if (std::exchange(behaved_wrongly_, true)) {
        report_.push_back(std::format("{}: {}", how, lines(wrong[0])[0]));
        return;
    }
    for (const std::string& what : wrong)
        report_.push_back(std::format("{}: {}", how, what));
    quote("stderr", result.err, report_);
}

void Run::compare_output(const std::string& out, std::vector<std::string>& wrong)
{
    if (!test_.source.empty()) {
        if (!test_.output.empty())
            compare_lines(out, test_.output, wrong);
        return;
    }
    fs::path file = test_.path;
    file.replace_extension(); // x.run.sl -> x.run, x.run/ -> x
    if (test_.path == test_.entry)
        file.replace_extension();
    file += ".out";
    const bool exists = fs::exists(file);
    if (out == (exists ? read_file(file) : std::string{}))
        return;
    // The first run writes it, and all others must print the same.
    if (tools_.bless && !std::exchange(has_blessed_, true)) {
        std::ofstream(file, std::ios::binary) << out;
        return;
    }
    if (!exists) {
        wrong.push_back(std::format("printed something, but there is no {}",
                                    file.filename().string()));
        quote("stdout", out, wrong);
        return;
    }
    compare_lines(out, read_file(file), wrong);
}

void Run::compare_lines(const std::string& out, const std::string& want,
                          std::vector<std::string>& wrong)
{
    if (out == want)
        return;
    const auto got_lines = lines(out);
    const auto want_lines = lines(want);
    const auto [got, expected] = std::ranges::mismatch(got_lines, want_lines);
    wrong.push_back(std::format(
        "line {} of the output is\n  {}\nnot\n  {}",
        std::distance(got_lines.begin(), got) + 1,
        got == got_lines.end() ? "(missing)" : *got,
        expected == want_lines.end() ? "(nothing)" : *expected));
}

} // namespace

std::string read_file(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>()};
}

std::expected<LangTest, std::string> read_test(const fs::path& path)
{
    const bool is_project = fs::is_directory(path);
    LangTest test{.path = fs::absolute(path).lexically_normal()};
    test.entry = is_project ? test.path / "main.sl" : test.path;
    const auto kind = kind_of(is_project ? path.filename().string()
                                         : path.stem().string());
    if (!kind) {
        return std::unexpected(std::format(
            "{}: the name does not say what it tests; use .ok, .reject, "
            ".trap, .run, or .ir before the end",
            path.string()));
    }
    test.kind = *kind;

    std::vector<fs::path> files;
    if (is_project) {
        for (const auto& file : fs::recursive_directory_iterator(test.path)) {
            if (file.path().extension() == ".sl")
                files.push_back(file.path());
            if (file.path().filename().string().ends_with("_test.sl"))
                test.is_test_files = true;
        }
    } else {
        files.push_back(test.entry);
    }
    for (const fs::path& file : files) {
        const std::string name =
            file.lexically_relative(test.entry.parent_path()).string();
        if (auto res = read_marks(file, name, test); !res)
            return std::unexpected(res.error());
    }
    if (test.kind == Kind::Reject && test.expected.empty())
        return std::unexpected(
            std::format("{}: no line is marked with '//~'", path.string()));
    if (test.kind == Kind::Trap && test.trap.empty())
        return std::unexpected(
            std::format("{}: no '//@ trap: code'", path.string()));
    return test;
}

TestList find_tests(const fs::path& root)
{
    TestList found;
    const auto add = [&found](const fs::path& path) {
        if (auto test = read_test(path))
            found.tests.push_back(*std::move(test));
        else
            found.problems.push_back(std::move(test.error()));
    };
    const auto add_document = [&found](const fs::path& path) {
        TestList examples = doc_tests(path);
        std::ranges::move(examples.tests, std::back_inserter(found.tests));
        std::ranges::move(examples.problems, std::back_inserter(found.problems));
    };
    const auto is_project = [](const fs::path& path) {
        return fs::is_directory(path) && fs::exists(path / "slang.toml");
    };
    if (!fs::exists(root)) {
        found.problems.push_back(std::format("{} does not exist", root.string()));
        return found;
    }
    if (root.extension() == ".md") {
        add_document(root);
        return found;
    }
    if (!fs::is_directory(root) || is_project(root)) {
        add(root);
        return found;
    }
    for (auto it = fs::recursive_directory_iterator(root);
         it != fs::recursive_directory_iterator{}; ++it) {
        if (is_project(it->path())) {
            it.disable_recursion_pending();
            add(it->path());
        } else if (it->path().extension() == ".sl") {
            add(it->path());
        } else if (it->path().extension() == ".md") {
            add_document(it->path());
        }
    }
    std::ranges::sort(found.tests, {}, &LangTest::path);
    std::ranges::sort(found.problems);

    // Name up to the first dot, with its directory.
    const auto stem = [](const LangTest& test) {
        const std::string name = test.path.filename().string();
        return test.path.parent_path() / name.substr(0, name.find('.'));
    };
    std::set<fs::path> accepted;
    for (const LangTest& test : found.tests) {
        if (test.kind == Kind::Ok || test.kind == Kind::Run)
            accepted.insert(stem(test));
    }
    for (const LangTest& test : found.tests) {
        if (test.source.empty() &&
            (test.kind == Kind::Reject || test.kind == Kind::Trap) &&
            !accepted.contains(stem(test)))
            found.problems.push_back(std::format(
                "{}: no accepted twin {}.ok.sl or .run.sl", test.path.string(),
                stem(test).filename().string()));
    }
    return found;
}

std::vector<std::string> run_test(const LangTest& test, const Tools& tools)
{
    return Run(test, tools)();
}

} // namespace slang::lang_test
