/// @file
/// @brief The commands and options of `slangc`, its help, and errors for wrong ones.

#include "parsed_options.hpp"

#include "slang/driver/driver.hpp"
#include "slang/support/logger.hpp"

#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

using namespace slang::driver;
using namespace slang::support;
using slang::driver_tests::parse;

TEST_CASE("The command line names a command and its files", "[driver]") {
  const auto dump = parse(
      {"build", "--emit=tokens", "--log-level=debug", "--log-filter", "lexer,driver", "input.sl"});
  REQUIRE(dump.has_value());
  CHECK(dump->command == Command::Build);
  CHECK(dump->emit == Emit::Tokens);
  CHECK(dump->log_level == LogLevel::Debug);
  CHECK(has_category(dump->log_categories, LogCategory::Lexer));
  CHECK(has_category(dump->log_categories, LogCategory::Driver));
  CHECK_FALSE(has_category(dump->log_categories, LogCategory::Codegen));
  CHECK(dump->input_files == std::vector<std::string>{"input.sl"});

  const auto run = parse({"run", "-O2", "a.sl", "--", "-x", "run"});
  REQUIRE(run.has_value());
  CHECK(run->command == Command::Run);
  CHECK(run->opt_level == slang::codegen::OptLevel::O2);
  CHECK(run->run_args == std::vector<std::string>{"-x", "run"});

  const auto build = parse({"build", "--count=alloc,coro", "-o", "x", "a.sl"});
  REQUIRE(build.has_value());
  CHECK(build->command == Command::Build);
  CHECK(build->output_path == "x");
  CHECK(build->profile_alloc);
  CHECK_FALSE(build->profile_region);
  CHECK(build->profile_coro);

  CHECK(build->error_format == slang::diag::ErrorFormat::Full);
  CHECK(parse({"check", "--error-format=short", "a.sl"})->error_format ==
        slang::diag::ErrorFormat::Short);

  CHECK(parse({"build"}).has_value());
  CHECK(parse({"check", "a.sl", "b.sl"}).has_value());
  CHECK(parse({"check", "-"}).has_value());
  CHECK(parse({"repl"})->command == Command::Repl);
  CHECK(parse({"build", "--emit", "ast", "-"})->emit == Emit::Ast);
  CHECK(parse({"build", "--emit=hir", "-"})->emit == Emit::Hir);
  CHECK(parse({"build", "--emit=obj", "-"})->emit == Emit::Obj);
  CHECK(parse({})->command == Command::Help);
  CHECK(parse({"--help"})->command == Command::Help);
  CHECK(parse({"--version"})->command == Command::Version);
  const auto run_help = parse({"run", "--help"});
  CHECK(run_help->command == Command::Help);
  CHECK(run_help->help_topic == Command::Run);
  CHECK(parse({"help", "test"})->help_topic == Command::Test);
  // The overview has no topic; 'help' has a help of its own.
  CHECK_FALSE(parse({})->help_topic.has_value());
  CHECK_FALSE(parse({"--help"})->help_topic.has_value());
  CHECK(parse({"help", "--help"})->help_topic == Command::Help);
  CHECK(parse({"help", "help"})->help_topic == Command::Help);
  std::ostringstream own;
  slang::driver::print_usage(own, Command::Help);
  CHECK(own.str().starts_with("Usage: slangc help [options] [<command>]"));
}

TEST_CASE("Wrong command lines are rejected", "[driver]") {
  const std::vector<std::vector<const char*>> wrong = {
      {"bogus"},
      {"a.sl"},
      {"--bogus"},
      {"run"},
      {"run", "a.sl", "b.sl"},
      {"run", "a.sl", "--bogus"},
      {"run", "a.sl", "-o", "x"},
      {"run", "a.sl", "--emit-comments"},
      {"build", "a.sl", "b.sl"},
      {"build", "a.sl", "-o"},
      {"build", "a.sl", "--count=bogus"},
      {"build", "a.sl", "--", "x"},
      {"check"},
      {"check", "--emit-obj", "a.sl"},
      {"check", "--error-format=bogus", "a.sl"},
      {"dump"},
      {"dump", "bogus", "a.sl"},
      {"dump", "ast"},
      {"dump", "ast", "a.sl", "b.sl"},
      {"repl", "a.sl"},
      {"explain"},
      {"build", "--emit=bogus", "a.sl"},
      {"build", "--emit-obj", "a.sl"},
      {"check", "--emit=ir", "a.sl"},
      {"run", "-O7", "a.sl"},
      {"check", "-O2", "a.sl"},
      {"explain", "--deny-warnings", "S0001"},
      {"help", "bogus"},
      {"run", "--fail-fast=yes", "a.sl"},
      {"run", "--asan", "a.sl"},
      {"run", "--race", "a.sl"},
      {"build", "--asan", "--race", "a.sl"},
  };
  for (const auto& args : wrong) {
    std::string line;
    for (const char* arg : args)
      line += std::string(" ") + arg;
    INFO("slangc" << line);
    CHECK_FALSE(parse(args).has_value());
  }
}

TEST_CASE("Flags that became commands name their replacement", "[driver]") {
  const std::vector<std::pair<const char*, const char*>> replaced = {
      {"--run", "slangc run"},
      {"--repl", "slangc repl"},
      {"--dump-tokens", "slangc build --emit=tokens"},
      {"--dump-ast", "slangc build --emit=ast"},
      {"--emit-hir", "slangc build --emit=hir"},
      {"--emit-ir", "slangc build --emit=ir"},
      {"--no-tokens", "slangc check"},
  };
  for (const auto& [flag, command] : replaced) {
    INFO(flag);
    const auto first = parse({flag, "a.sl"});
    REQUIRE_FALSE(first.has_value());
    CHECK(first.error().contains(command));
    const auto later = parse({"check", "a.sl", flag});
    REQUIRE_FALSE(later.has_value());
    CHECK(later.error().contains(command));
  }
  CHECK(parse({"a.sl"}).error().contains("slangc run a.sl"));
}

TEST_CASE("Every command has its own help, and misspelt words a suggestion", "[driver][cli]") {
  const auto run = [](std::vector<const char*> args) {
    const auto opts = parse(std::move(args));
    REQUIRE(opts.has_value());
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(Driver(*opts).run(in, out, err) == 0);
    CHECK(err.str().empty());
    return out.str();
  };
  for (const char* command : {"run", "build", "check", "test", "explain", "repl", "help"}) {
    INFO(command);
    const std::string help = run({command, "--help"});
    CHECK(help.starts_with(std::string("Usage: slangc ") + command));
    CHECK(run({"help", command}) == help);
    CHECK(run({command, "-h"}) == help);
    // Lines fit a terminal of 80 columns.
    for (const auto line : std::views::split(help, '\n'))
      CHECK(std::string_view(line).size() <= 80);
  }
  CHECK(run({"build", "--help"}).contains("--emit="));
  CHECK_FALSE(run({"check", "--help"}).contains("--emit="));
  CHECK(run({"help"}).contains("'slangc help <command>'"));
  CHECK(run({"--version"}).starts_with("slangc "));

  CHECK(parse({"biuld", "a.sl"}).error().contains("did you mean 'build'?"));
  CHECK(parse({"build", "--emti=ir", "a.sl"}).error().contains("did you mean '--emit'?"));
  CHECK(parse({"dump", "ir", "a.sl"})
            .error()
            .contains("'slangc dump ir' is now 'slangc build --emit=ir'"));
  CHECK(parse({"check", "--emit=ir", "a.sl"}).error().contains("'--emit' is for 'slangc build'"));
  CHECK(parse({"check", "--target=aarch64-linux-gnu", "a.sl"}).has_value());
  CHECK(parse({"build", "--emit-obj", "a.sl"}).error().contains("--emit=obj"));
}

TEST_CASE("run, test, and -O0 check for overflow, other builds when told", "[driver]") {
  const auto checks = [](std::vector<const char*> args) {
    args.push_back("a.sl");
    const auto options = parse(std::move(args));
    REQUIRE(options.has_value());
    return checks_overflow(*options);
  };
  CHECK(checks({"run"}));
  CHECK(checks({"run", "-O3"}));
  CHECK(checks({"build"}));
  CHECK(checks({"build", "-O2", "--overflow-checks"}));
  CHECK_FALSE(checks({"build", "-O1"}));
  CHECK_FALSE(checks({"build", "--emit=ir", "-O3"}));
}
