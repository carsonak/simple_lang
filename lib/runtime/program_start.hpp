/// @file
/// @brief What the runtime does before a program begins.
#ifndef SLANG_RUNTIME_PROGRAM_START_HPP
#define SLANG_RUNTIME_PROGRAM_START_HPP

namespace slang::rt {

/// @brief Brings the process into the state that programs count on, whoever started it.
///
/// - Stdin, stdout, and stderr are open, on `/dev/null` if need be. Otherwise the first files that
///   the program opens get their numbers, and what it prints goes into them.
/// - Writing where nobody reads any more is an error and no signal. Printing still ends the program
///   then, see rt_output.cpp.
/// - When `new` finds no memory, the program stops with RT0003, as everywhere else.
void prepare_process() noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_PROGRAM_START_HPP
