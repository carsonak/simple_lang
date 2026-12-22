/// @file
/// @brief What a scenario can say about the world around the scheduler.
#ifndef SLANG_TESTS_RUNTIME_CORO_SCHEDULER_ALONE_HPP
#define SLANG_TESTS_RUNTIME_CORO_SCHEDULER_ALONE_HPP

#include <cstddef>
#include <functional>
#include <string_view>

namespace slang::rt::test {

/// Called with the code of a trap, instead of failing the scenario. The program goes on
/// after it, so it has to end what the trap was about.
extern std::function<void(std::string_view code)> g_on_trap;

/// What count_process_threads() gives; 0 for not known.
extern std::size_t g_process_threads;

} // namespace slang::rt::test

#endif // SLANG_TESTS_RUNTIME_CORO_SCHEDULER_ALONE_HPP
