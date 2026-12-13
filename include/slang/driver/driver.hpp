#ifndef SLANG_DRIVER_DRIVER_HPP
#define SLANG_DRIVER_DRIVER_HPP

#include <expected>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

namespace slang::driver {

/// Parsed CLI options controlling the compiler frontend driver.
struct DriverOptions {
    std::vector<std::string> input_files;
    support::LogLevel log_level = support::LogLevel::Off;
    support::LogCategory log_categories = support::LogCategory::All;
    bool emit_comments = false;
    bool dump_tokens = true;
    bool show_help = false;
    bool interactive = false;
};

[[nodiscard]] std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv);

void print_usage(std::ostream& out, std::string_view program_name);

/// Coordinates source loading, lexing, diagnostics rendering, and logging.
class Driver {
public:
    explicit Driver(DriverOptions options = {});

    [[nodiscard]] int run(std::istream& in, std::ostream& out,
                          std::ostream& err, std::ostream* log_sink = nullptr);

    [[nodiscard]] int run_buffer(const source::SourceBuffer& buffer,
                                 std::ostream& out, std::ostream& err,
                                 support::Logger& logger) const;

    [[nodiscard]] int run_interactive(std::istream& in, std::ostream& out,
                                      std::ostream& err,
                                      support::Logger& logger) const;

private:
    DriverOptions options_;
};

} // namespace slang::driver

#endif // SLANG_DRIVER_DRIVER_HPP
