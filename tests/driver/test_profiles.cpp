/// @file
/// @brief Profiles and `[build]` in `slang.toml`: which setting wins.

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "build_profile.hpp"
#include "slang/driver/driver.hpp"
#include "slang/module/manifest.hpp"

using namespace slang::driver;
using slang::codegen::OptLevel;

namespace {

/// @brief Parses a command line.
/// @param args Arguments after the program name.
/// @return The options; the test fails when they do not parse.
DriverOptions parse(std::vector<const char*> args)
{
    args.insert(args.begin(), "slangc");
    auto opts = parse_cli_args(static_cast<int>(args.size()), args.data());
    REQUIRE(opts.has_value());
    return *opts;
}

/// @brief Parses `slang.toml` text with a package name in front.
/// @param body Tables after `[package]`.
/// @return The manifest; the test fails when it does not parse.
slang::module::Manifest manifest(const std::string& body)
{
    auto m = slang::module::parse_manifest("[package]\nname = \"p\"\n" + body);
    INFO((m ? std::string() : m.error()));
    REQUIRE(m.has_value());
    return *m;
}

} // namespace

TEST_CASE("Built-in profiles work without slang.toml", "[driver][profile]")
{
    auto dev = parse({"build", "a.sl"});
    REQUIRE(apply_build_settings(dev, nullptr).has_value());
    CHECK(dev.opt_level == OptLevel::O0);
    auto release = parse({"build", "--profile=release", "a.sl"});
    REQUIRE(apply_build_settings(release, nullptr).has_value());
    CHECK(release.opt_level == OptLevel::O2);
    CHECK(release.trace == TraceLevel::Names);
}

TEST_CASE("The command line wins, then the profile, then [build]", "[driver][profile]")
{
    const auto m = manifest("[build]\nopt-level = 1\ntarget-cpu = \"x86-64-v2\"\n"
                            "[profile.release]\nopt-level = 3\n");
    auto dev = parse({"build", "a.sl"});
    REQUIRE(apply_build_settings(dev, &m).has_value());
    CHECK(dev.opt_level == OptLevel::O1); // [build] above the built-in dev
    CHECK(dev.target_cpu == "x86-64-v2");
    auto release = parse({"build", "--profile=release", "a.sl"});
    REQUIRE(apply_build_settings(release, &m).has_value());
    CHECK(release.opt_level == OptLevel::O3);
    CHECK(release.trace == TraceLevel::Names); // still from the built-in release
    auto given = parse({"build", "--profile=release", "-O0", "--target-cpu=native", "a.sl"});
    REQUIRE(apply_build_settings(given, &m).has_value());
    CHECK(given.opt_level == OptLevel::O0);
    CHECK(given.target_cpu == "native");
}

TEST_CASE("A profile may inherit from another", "[driver][profile]")
{
    const auto m = manifest("[profile.bench]\ninherits = \"release\"\nframe-pointers = true\n");
    auto bench = parse({"build", "--profile=bench", "a.sl"});
    REQUIRE(apply_build_settings(bench, &m).has_value());
    CHECK(bench.opt_level == OptLevel::O2);
    CHECK(bench.frame_pointers);
}

TEST_CASE("Without a setting, run and test use this processor and build the baseline",
          "[driver][profile]")
{
    CHECK(target_cpu_name(parse({"run", "a.sl"})) == "native");
    CHECK(target_cpu_name(parse({"test"})) == "native");
    CHECK(target_cpu_name(parse({"build", "a.sl"})).empty());
    const auto m = manifest("[build]\ntarget-cpu = \"x86-64\"\n");
    auto run = parse({"run", "a.sl"});
    REQUIRE(apply_build_settings(run, &m).has_value());
    CHECK(target_cpu_name(run) == "x86-64");
}

TEST_CASE("Wrong profiles and settings are errors", "[driver][profile]")
{
    auto unknown = parse({"build", "--profile=relaese", "a.sl"});
    const auto none = apply_build_settings(unknown, nullptr);
    REQUIRE_FALSE(none.has_value());
    CHECK(none.error().find("did you mean 'release'") != std::string::npos);

    const auto cycle = manifest("[profile.a]\ninherits = \"b\"\n[profile.b]\ninherits = \"a\"\n");
    auto a = parse({"build", "--profile=a", "a.sl"});
    CHECK_FALSE(apply_build_settings(a, &cycle).has_value());

    const std::vector<std::string> wrong = {
        "[build]\nopt-levle = 2\n",
        "[build]\nopt-level = 7\n",
        "[build]\ntrace = \"all\"\n",
        "[build]\nframe-pointers = yes\n",
        "[build]\ninherits = \"release\"\n",
    };
    for (const std::string& body : wrong) {
        INFO(body);
        const auto m = slang::module::parse_manifest("[package]\nname = \"p\"\n" + body);
        REQUIRE_FALSE(m.has_value());
        CHECK(m.error().find("slang.toml:") == 0);
    }
    const auto hint = slang::module::parse_manifest("[package]\nname = \"p\"\n[build]\nopt-levle = 2\n");
    CHECK(hint.error().find("did you mean 'opt-level'") != std::string::npos);
}
