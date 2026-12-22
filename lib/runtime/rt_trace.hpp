/// @file
/// @brief The calls that led to a trap, printed after its message.
///
/// The frames come from the unwind tables, names from the symbol tables of
/// the executable and of code made while the program runs, and lines from the
/// DWARF line tables that `--trace=lines` adds. A frame prints what exists for
/// it, so code built at other trace levels, or written in C, mixes freely.

#ifndef SLANG_RUNTIME_RT_TRACE_HPP
#define SLANG_RUNTIME_RT_TRACE_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace slang::rt {

/// @brief What is known about one frame.
struct TraceFrame {
    std::uintptr_t address = 0; ///< An address inside the call or the trap.
    std::string name;           ///< Symbol name as linked; empty when unknown.
    std::string file;           ///< Source file; empty without a line table.
    unsigned line = 0;          ///< Source line; 0 without a line table.
};

/// @brief Turns a symbol name into the spelling of the source.
///
/// `_.area` is `area` of the program's own module; `Pair__i64__str.fmt` is
/// `Pair![i64, str].fmt`; `_xx` in a type argument is the character with hex
/// code `xx`.
/// @param symbol Name as linked.
/// @return Name as written in the program.
[[nodiscard]] std::string source_name(std::string_view symbol);

/// @brief Writes one frame as `  at name (file:line)`, `  at name`, or
///        `  at 0x... (no name)`.
/// @param frame What is known about the frame.
/// @return The line, ending in a newline.
[[nodiscard]] std::string format_frame(const TraceFrame& frame);

/// @brief Describes one address of the program.
/// @param code Address inside a call.
/// @param function Name to use when there is no symbol, or null.
/// @return As format_frame().
[[nodiscard]] std::string format_place(std::uintptr_t code, const char* function);

/// @brief Notes the calls that the calling thread is in. Safe in a signal handler.
/// @param room Where the addresses go, most recent call first.
/// @return How many there are.
[[nodiscard]] std::size_t capture_calls(std::span<std::uintptr_t> room) noexcept;

/// @brief Names calls as print_trace() does, without where the coroutine was started.
/// @param calls Addresses from capture_calls().
/// @return A line for each call of the program; empty when none has a name.
[[nodiscard]] std::string format_calls(std::span<const std::uintptr_t> calls);

/// @brief Writes the calls that led here to @p out, most recent first.
///
/// Frames of the runtime itself are left out, and the walk ends at the
/// program's entry or, in a coroutine, at the start of the coroutine, followed
/// by the place that started it. Nothing is written when no frame has a name,
/// as in a program built with `--trace=none`.
/// @param out Where the lines go.
void print_trace(std::FILE* out);

/// @brief Records, for the coroutine that this thread runs, where it was
///        started.
/// @param spawned_at Return address of the call that started it, or 0 when
///        the thread leaves the coroutine.
void set_coroutine_start(std::uintptr_t spawned_at);

/// @brief Swaps the thread-local function-trace stack with @p slot on coroutine resume/suspend.
/// @param slot Per-coroutine opaque trace-stack pointer.
void swap_trace_stack(void*& slot) noexcept;

/// @brief Frees a per-coroutine trace stack saved in @p slot when the coroutine finishes.
/// @param slot Per-coroutine opaque trace-stack pointer (NULL-safe).
void destroy_trace_stack(void* slot) noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_RT_TRACE_HPP
