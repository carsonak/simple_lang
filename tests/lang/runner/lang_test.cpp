/// @file
/// @brief Finds, reads, and runs language tests.

#include "lang_test.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <csignal>
#include <format>
#include <fstream>
#include <iterator>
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

namespace {

/// @brief Splits a text at white space.
/// @param text Text to split.
/// @return The words.
std::vector<std::string> words(std::string_view text)
{
    std::vector<std::string> out;
    constexpr std::string_view kSpace = " \t\r\n";
    std::size_t at = text.find_first_not_of(kSpace);
    while (at != std::string_view::npos) {
        const std::size_t end = std::min(text.find_first_of(kSpace, at), text.size());
        out.emplace_back(text.substr(at, end - at));
        at = text.find_first_not_of(kSpace, end);
    }
    return out;
}

/// @brief Splits a text into lines.
/// @param text Text to split.
/// @return The lines, without their ends.
std::vector<std::string_view> lines(std::string_view text)
{
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        out.push_back(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return out;
}

/// @brief Removes white space at both ends.
/// @param text Text to trim.
/// @return The part between.
std::string_view trim(std::string_view text)
{
    constexpr std::string_view kSpace = " \t\r\n";
    const std::size_t first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

/// @brief Reads a whole number.
/// @param text Digits.
/// @return The number, or `std::nullopt` when @p text is anything else.
std::optional<int> to_number(std::string_view text)
{
    int value = 0;
    const auto [end, ec] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size())
        return std::nullopt;
    return value;
}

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

/// @brief Keeps only the text of `///` comments, on the same lines.
/// @param source A simple_lang file.
/// @return Markdown with an empty line for every line of code.
std::string doc_comments(std::string_view source)
{
    std::string text;
    for (std::string_view line : lines(source)) {
        line = trim(line);
        if (line.starts_with("///")) {
            line.remove_prefix(line.starts_with("/// ") ? 4 : 3);
            text += line;
        }
        text += '\n';
    }
    return text;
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
    std::vector<std::string> operator()()
    {
        switch (test_.kind) {
        case Kind::Ok: accept(); break;
        case Kind::Reject: reject(); break;
        case Kind::Ir: check_ir(); break;
        case Kind::Trap:
        case Kind::Run: execute_both(); break;
        }
        return std::move(report_);
    }

private:
    /// @brief Starts a process in the temporary directory.
    /// @param args Program and arguments.
    /// @param input Standard input.
    /// @return How it ended; `std::nullopt` when it could not run to its end.
    std::optional<ProcessResult> start(std::vector<std::string> args,
                                       std::string input = {})
    {
        auto result = support::run_process(ProcessRequest{
            .args = std::move(args),
            .input = std::move(input),
            .directory = dir_.path(),
            .timeout = test_.timeout,
        });
        if (!result) {
            report_.push_back(result.error());
            return std::nullopt;
        }
        if (result->timed_out) {
            report_.push_back(std::format("ran for more than {} s",
                                          test_.timeout.count()));
            quote("stderr", result->err, report_);
            return std::nullopt;
        }
        return *std::move(result);
    }

    /// @brief Starts the compiler.
    /// @param command Command, e.g. `check`, and its own options.
    /// @return As for start().
    std::optional<ProcessResult> compile(std::vector<std::string> command)
    {
        // A test of another rule may declare what it does not use.
        if (command.front() == "build" && !expects_unused())
            command.push_back("--allow-unused");
        command.insert(command.begin(), tools_.slangc.string());
        command.insert(command.end(), test_.flags.begin(), test_.flags.end());
        command.push_back("--error-format=short");
        command.push_back(test_.entry.string());
        return start(std::move(command));
    }

    /// @brief Tells whether a code reports a function, type, constant,
    ///        parameter or field that is never used.
    /// @param code A code, such as `W0006`.
    /// @return `true` for `W0006`, `W0007` and `W0008`.
    static bool is_unused_item(std::string_view code)
    {
        return code == "W0006" || code == "W0007" || code == "W0008";
    }

    /// @brief Tells whether the test is about names that are never used.
    /// @return `true` when it expects one of the codes of is_unused_item(),
    ///         or tests one of the rules about them.
    [[nodiscard]] bool expects_unused() const
    {
        return std::ranges::any_of(test_.expected,
                                   [](const Finding& f) {
                                       return is_unused_item(f.code);
                                   }) ||
               std::ranges::any_of(test_.rules, [](const std::string& rule) {
                   return rule.starts_with("warn.unused_");
               });
    }

    /// @brief Leaves out the warnings about unused names of a test that is
    ///        about something else.
    /// @param err What the compiler wrote, one diagnostic per line.
    /// @return The other lines.
    [[nodiscard]] std::string other_than_unused(std::string_view err) const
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

    /// @brief Checks that the compiler gives exactly the expected codes.
    /// @param result How the compiler ended.
    void compare_findings(const ProcessResult& result)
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

    /// @brief Compiles the test files of a project, and runs their tests.
    void run_test_files()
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

    void accept()
    {
        if (test_.is_test_files)
            return run_test_files();
        // Up to the IR, which LLVM's verifier checks.
        if (const auto result = compile({"build", "--emit=ir"}))
            compare_findings(*result);
    }

    void reject()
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

    /// @brief Checks that the message printed for the page's code is one the
    ///        page gives.
    /// @param err What the compiler or the program printed.
    /// @param mark What precedes the message, such as `[S0010]: `.
    void compare_messages(std::string_view err, std::string_view mark)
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

    void check_ir()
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

    /// @brief Runs the program in the compiler's own process and as an
    ///        optimised executable. Both must behave as expected.
    void execute_both()
    {
        const std::string input =
            test_.input.empty() ? std::string{} : read_file(test_.input);
        // Few optimizations, so that the accesses to check are still there.
        if (!tools_.sanitizer.empty())
            return execute_built({"-O1", tools_.sanitizer}, input);
        std::vector<std::string> run{tools_.slangc.string(), "run"};
        run.insert(run.end(), test_.flags.begin(), test_.flags.end());
        run.insert(run.end(),
                   {"--error-format=short", test_.entry.string(), "--"});
        run.insert(run.end(), test_.args.begin(), test_.args.end());
        if (const auto result = start(run, input))
            compare_behaviour("slangc run", *result);
        if (report_.empty())
            execute_built({"-O3"}, input);
    }

    /// @brief Runs the program as an executable.
    /// @param flags How to build it.
    /// @param input Standard input.
    void execute_built(std::vector<std::string> flags, const std::string& input)
    {
        const std::string how = "built with " + flags.back();
        const fs::path exe = dir_.path() / "program";
        flags.insert(flags.begin(), {"build", "-o", exe.string()});
        // Arithmetic that does not fit wraps in an optimised build, unless told.
        if (test_.kind == Kind::Trap)
            flags.push_back("--overflow-checks");
        const auto built = compile(std::move(flags));
        if (!built)
            return;
        if (!built->succeeded() || !other_than_unused(built->err).empty()) {
            report_.push_back(
                std::format("slangc build ended with {}", built->describe()));
            quote("stderr", built->err, report_);
            return;
        }
        std::vector<std::string> program{exe.string()};
        program.insert(program.end(), test_.args.begin(), test_.args.end());
        if (const auto result = start(program, input))
            compare_behaviour(how, *result);
    }

    /// @brief Compares what a program did with what it should do.
    /// @param how How it was run, for the report.
    /// @param result How it ended.
    void compare_behaviour(std::string_view how, const ProcessResult& result)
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
        for (const std::string& what : wrong)
            report_.push_back(std::format("{}: {}", how, what));
        quote("stderr", result.err, report_);
    }

    /// @brief Compares the output with `x.out`, or rewrites that file.
    /// @param out What the program printed.
    /// @param wrong Receives the differences.
    void compare_output(const std::string& out, std::vector<std::string>& wrong)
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
        if (tools_.bless) {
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

    /// @brief Reports the first line in which two texts differ.
    /// @param out What the program printed.
    /// @param want What it should print.
    /// @param wrong Receives the difference.
    static void compare_lines(const std::string& out, const std::string& want,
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

    LangTest test_;
    const Tools& tools_;
    TempDir dir_;
    std::vector<std::string> report_;
};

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

TestList doc_tests(const fs::path& path)
{
    TestList found;
    std::string text = read_file(path);
    if (path.extension() == ".sl")
        text = doc_comments(text);
    LangTest test;
    std::vector<ExampleFile> files; // Of the next example.
    std::string file_name;          // Of the block that is such a file.
    bool in_example = false; // Inside a block of simple_lang.
    bool in_output = false;  // Inside what the last example prints.
    bool in_other = false;   // Inside a block of something else.
    bool takes_output = false;
    bool in_message = false;  // Inside the messages of an error page.
    std::vector<std::string> messages;
    std::size_t number = 0;
    for (const std::string_view line : lines(text)) {
        ++number;
        const std::string_view bare = trim(line);
        if (in_message && !bare.starts_with("```")) {
            if (!bare.empty())
                messages.emplace_back(bare);
            continue;
        }
        if (in_message) {
            in_message = false;
            continue;
        }
        if (bare == "```text message") {
            in_message = true;
            continue;
        }
        if (!bare.starts_with("```")) {
            if (in_example)
                test.source.append(line).push_back('\n');
            else if (in_output)
                found.tests.back().output.append(line).push_back('\n');
            else if (!in_other && !bare.empty())
                takes_output = false;
            continue;
        }
        if (in_example || in_output || in_other) {
            takes_output = in_example && test.kind == Kind::Run;
            if (in_example && !file_name.empty()) {
                files.push_back({.name = std::exchange(file_name, {}),
                                 .source = std::exchange(test, {}).source});
            } else if (in_example) {
                test.files = std::exchange(files, {});
                found.tests.push_back(std::exchange(test, {}));
            }
            in_example = in_output = in_other = false;
            continue;
        }
        const std::string_view info = bare.substr(3);
        if (info.empty())
            found.problems.push_back(std::format(
                "{}:{}: a block without a language; write 'slang', or 'text'",
                path.string(), number));
        const auto marks = words(info);
        in_output = takes_output && info == "text output";
        in_example = !marks.empty() && marks[0] == "slang" &&
                     !info.contains(" ignore=");
        in_other = !in_output && !in_example;
        if (!in_example)
            continue;
        test.path = std::format("{}:{}", path.string(), number);
        const auto value = [&marks](std::string_view key) {
            return std::string_view(marks[1]).substr(key.size());
        };
        if (marks.size() == 1)
            continue;
        if (marks.size() == 2 && marks[1] == "run") {
            test.kind = Kind::Run;
        } else if (marks.size() == 2 && marks[1] == "test") {
            test.is_test_files = true;
        } else if (marks.size() == 2 && marks[1].starts_with("file=")) {
            file_name = value("file=");
        } else if (marks.size() == 2 && marks[1].starts_with("trap=")) {
            test.kind = Kind::Trap;
            test.trap = value("trap=");
        } else if (marks.size() == 2 && marks[1].starts_with("reject=")) {
            test.kind = Kind::Reject;
            for (const auto code : std::views::split(value("reject="), ',')) {
                test.expected.push_back({.file = {},
                                         .line = 0,
                                         .code = std::string(
                                             std::string_view(code))});
                // A warning fails the build only when asked to.
                if (test.expected.back().code.starts_with('W') &&
                    !std::ranges::contains(test.flags, "--deny-warnings"))
                    test.flags.emplace_back("--deny-warnings");
            }
        } else {
            found.problems.push_back(std::format(
                "{}: unknown mark in '{}'; use reject=, trap=, run, test, file=, or ignore=",
                test.path.string(), bare));
        }
    }
    if (!files.empty())
        found.problems.push_back(std::format(
            "{}: no example uses '{}'", path.string(), files.front().name.string()));
    // A failing example of an error page must print one of the page's messages.
    if (!messages.empty())
        for (LangTest& example : found.tests)
            if (example.kind == Kind::Reject || example.kind == Kind::Trap) {
                example.messages = messages;
                example.message_code = path.stem().string();
            }
    return found;
}

bool message_matches(std::string_view pattern, std::string_view message)
{
    // Split the pattern at its holes; the literal parts must appear in order,
    // the first at the start, the last at the end, each hole taking at least
    // one character. Earliest matches leave the most room to what follows.
    std::vector<std::string_view> parts;
    std::size_t from = 0;
    while (true) {
        const std::size_t open = pattern.find('{', from);
        const std::size_t close =
            open == std::string_view::npos ? open : pattern.find('}', open);
        if (close == std::string_view::npos) {
            parts.push_back(pattern.substr(from));
            break;
        }
        parts.push_back(pattern.substr(from, open - from));
        from = close + 1;
    }
    if (parts.size() == 1)
        return pattern == message;
    if (!message.starts_with(parts.front()) || !message.ends_with(parts.back()) ||
        message.size() < parts.front().size() + parts.back().size() + parts.size() - 1)
        return false;
    std::size_t at = parts.front().size();
    const std::size_t end = message.size() - parts.back().size();
    for (std::size_t i = 1; i + 1 < parts.size(); ++i) {
        const std::size_t found = message.substr(0, end).find(parts[i], at + 1);
        if (found == std::string_view::npos)
            return false;
        at = found + parts[i].size();
    }
    return at < end;
}

TestList find_examples(const fs::path& root)
{
    TestList found;
    const auto add = [&found](const fs::path& path) {
        if (path.extension() != ".md" && path.extension() != ".sl")
            return;
        TestList examples = doc_tests(path);
        std::ranges::move(examples.tests, std::back_inserter(found.tests));
        std::ranges::move(examples.problems, std::back_inserter(found.problems));
    };
    if (!fs::is_directory(root)) {
        add(root);
        return found;
    }
    for (const auto& file : fs::recursive_directory_iterator(root))
        add(file.path());
    std::ranges::sort(found.tests, {}, &LangTest::path);
    std::ranges::sort(found.problems);
    return found;
}

std::vector<std::string> run_test(const LangTest& test, const Tools& tools)
{
    return Run(test, tools)();
}

} // namespace slang::lang_test
