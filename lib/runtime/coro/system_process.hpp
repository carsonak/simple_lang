/// @file
/// @brief What the runtime asks of the system about processes.
///
/// Another system needs an implementation of this file beside those of system_io.hpp and
/// poller.hpp. posix_process.cpp is the one for Linux: the handle of a program is a
/// `pidfd`, which the poller can watch and which never means another program, unlike a
/// number that the system uses again.
#ifndef SLANG_RUNTIME_CORO_SYSTEM_PROCESS_HPP
#define SLANG_RUNTIME_CORO_SYSTEM_PROCESS_HPP

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace slang::rt {

/// @brief Where a standard stream of a started program leads. Numbered as SLANG_STREAM_*.
enum class StreamTarget : std::int32_t { Inherit, Null, Pipe };

/// @brief What to start.
struct ProgramToStart {
    std::vector<std::string> words;       ///< the program and its arguments; not empty
    std::string directory;                ///< empty for the same as this program's
    std::array<StreamTarget, 3> streams{}; ///< input, output, errors
};

/// @brief A program that was started. Whoever gets it owns the descriptors.
struct StartedProgram {
    int descriptor = -1;                     ///< ready to read once the program has ended
    std::int64_t id = 0;                     ///< its number
    std::array<int, 3> pipes{{-1, -1, -1}}; ///< this program's ends, or -1
};

/// @name Results are 0, or the system's error negated
/// @{



/// @brief Starts a program. Blocks the thread until it runs, which takes about a
///        millisecond.
/// @param program What to start.
/// @param started Set when it worked.
/// @param is_not_found Set to whether there is no such program.
/// @return 0, or the error negated.
[[nodiscard]] std::int32_t start_program(const ProgramToStart& program,
                                         StartedProgram& started, bool& is_not_found);
/// @brief Collects a program that has ended.
/// @param descriptor StartedProgram::descriptor.
/// @return As slang_rt_process_try_wait().
[[nodiscard]] std::int64_t collect_program(int descriptor) noexcept;
/// @brief Ends a program.
/// @param descriptor StartedProgram::descriptor.
/// @param at_once Whether without asking it.
/// @return 0, or the error negated.
[[nodiscard]] std::int32_t end_program_of(int descriptor, bool at_once) noexcept;
/// @brief Turns requests to end this process into bytes in a pipe.
/// @param descriptor Set to the end to read from.
/// @return 0, or the error negated.
[[nodiscard]] std::int32_t watch_stop_requests(int& descriptor) noexcept;
/// @}
/// @brief Undoes watch_stop_requests(), so that such a request ends this process again.
void restore_stop_signals() noexcept;

/// @brief The number of this process.
/// @return As the system counts.
[[nodiscard]] std::int64_t this_process_id() noexcept;
/// @brief Ends this process, and does nothing else.
/// @param status Exit status.
[[noreturn]] void end_this_process(std::int32_t status) noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SYSTEM_PROCESS_HPP
