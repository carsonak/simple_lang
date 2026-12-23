/// @file
/// @brief Links object files with the runtime into an executable, for this machine or another
///        system.

#ifndef SLANG_CODEGEN_LINKER_HPP
#define SLANG_CODEGEN_LINKER_HPP

#include "slang/codegen/pass_pipeline.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace slang::support {
class Logger;
} // namespace slang::support

namespace slang::codegen {

/// @brief What to link, and for which system.
struct LinkRequest {
  std::vector<std::filesystem::path> objects; ///< Object files of the program.
  std::vector<std::filesystem::path> runtime; ///< Archives of the runtime for the same system.
  std::filesystem::path output;               ///< The executable.
  Sanitizer sanitizer = Sanitizer::None;      ///< What objects and runtime were built with.
  bool strip = false;                         ///< Leaves the symbols out (`--trace=none`).
  std::string target = {};                    ///< Another system's triple; empty for this machine.
  std::string linker = {};                    ///< `--linker`; empty to choose one.
};

/// @brief Works out the command that links a program.
///
/// A C++ compiler does the linking, since it knows where a system keeps its libraries. For this
/// machine that is the one that built the runtime. For another system it is `clang++`, which is
/// told the system, or the program that the request names. A compiler made for one system, such as
/// `aarch64-linux-gnu-g++`, knows no option for that and gets none.
/// @param request What to link.
/// @return Program and arguments, or which program is missing.
[[nodiscard]] std::expected<std::vector<std::string>, std::string>
linker_command(const LinkRequest& request);

/// @brief Links a program.
/// @param request What to link.
/// @param logger Gets the command and its time; may be null.
/// @return Nothing, or what the linker complained about.
[[nodiscard]] std::expected<void, std::string> link_executable(const LinkRequest& request,
                                                               support::Logger* logger = nullptr);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_LINKER_HPP
