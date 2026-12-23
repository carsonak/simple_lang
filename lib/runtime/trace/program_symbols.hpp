/// @file
/// @brief Names and lines for addresses of the running program.
#ifndef SLANG_RUNTIME_TRACE_PROGRAM_SYMBOLS_HPP
#define SLANG_RUNTIME_TRACE_PROGRAM_SYMBOLS_HPP

#if defined(__linux__)

#include "../call_place.hpp"
#include "../rt_trace.hpp"
#include "elf_image.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace slang::rt {

/// @brief The symbols and lines of the program, read for one report.
class ProgramSymbols {
public:
  /// @brief Maps the executable, or takes the code that `slangc run` has made.
  ProgramSymbols();
  ~ProgramSymbols();

  ProgramSymbols(const ProgramSymbols&) = delete;
  ProgramSymbols& operator=(const ProgramSymbols&) = delete;

  /// @brief Looks up an address.
  /// @param call The call.
  /// @return What is known about it.
  [[nodiscard]] TraceFrame describe(const CallPlace& call) const;

private:
  /// @brief The executable, mapped from `/proc/self/exe`, and its load bias.
  struct Executable {
    const unsigned char* data = nullptr; ///< Its bytes, or null.
    std::size_t size = 0;                ///< Their count.
    std::uintptr_t bias = 0;             ///< Where it was loaded, less where it was linked for.
  };

  /// @brief Maps the executable into memory to read its tables.
  /// @return The mapping, empty when it cannot be read.
  static Executable map_executable();

  Executable executable_;
  std::vector<ElfImage> images_;
};

} // namespace slang::rt

#endif // __linux__

#endif // SLANG_RUNTIME_TRACE_PROGRAM_SYMBOLS_HPP
