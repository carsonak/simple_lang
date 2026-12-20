/// @file
/// @brief Implementation of the helpers that run programs against std.

#include "std_program.hpp"
#include "../support/temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <sys/wait.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <system_error>

#include "slang/driver/driver.hpp"

using slang::driver::Driver;
using slang::driver::DriverOptions;

int run_std_program(const std::string& name, const std::string& src,
                    const std::string& command)
{
    return run_std_program_with(name, src, [](DriverOptions&) {}, command);
}

int run_std_program_with(const std::string& name, const std::string& src,
                         const std::function<void(DriverOptions&)>& adjust,
                         const std::string& command)
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;

    const fs::path tmp = slang::test_support::unique_temp_dir(name);
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    const fs::path main_sl = tmp / "main.sl";
    std::ofstream(main_sl) << src;

    const fs::path exe_out = tmp / "program";
    DriverOptions opts;
    opts.command = slang::driver::Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.std_path = std_dir.string();
    opts.output_path = exe_out.string();
    opts.input_files = {main_sl.string()};
    adjust(opts);
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str() == "");
    if (!fs::exists(exe_out))
        return -1;
    const int rc =
        std::system(std::format("cd '{}' && {}", tmp.string(), command).c_str());
    fs::remove_all(tmp, ec);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

std::string std_errors(const std::string& name, const std::string& src)
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;
    const fs::path tmp = slang::test_support::unique_temp_dir(name);
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    std::ofstream(tmp / "main.sl") << src;
    DriverOptions opts;
    opts.command = slang::driver::Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.std_path = std_dir.string();
    opts.output_path = (tmp / "program").string();
    opts.input_files = {(tmp / "main.sl").string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) != 0);
    fs::remove_all(tmp, ec);
    return err.str();
}
