/// @file
/// @brief The calls that led to a trap: finds them with the unwind tables, and prints them.

#include "rt_trace.hpp"

#include "trace/program_symbols.hpp"
#include "trace/symbol_names.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <unwind.h>

namespace slang::rt {

namespace {

/// @brief What set_running_coroutine() was told last.
thread_local const void* t_coroutine = nullptr;
thread_local std::string (*t_describe_coroutine)(const void*) = nullptr;

/// @brief Collects return addresses while the unwinder walks the stack.
struct Walk {
  std::span<CallPlace> calls; ///< Room for them, most recent first.
  std::size_t count = 0;      ///< How many were found.
};

/// @brief Records one frame of the walk.
/// @param ctx The unwinder's frame.
/// @param arg The Walk.
/// @return Whether to go on.
_Unwind_Reason_Code record_frame(_Unwind_Context* ctx, void* arg) {
  auto& walk = *static_cast<Walk*>(arg);
  int before = 0;
  std::uintptr_t pc = _Unwind_GetIPInfo(ctx, &before);
  if (pc == 0)
    return _URC_END_OF_STACK;
  // A return address is the instruction after the call; one byte back lies inside the call, in the
  // right function and on the right line.
  if (before == 0)
    --pc;
  walk.calls[walk.count++].code = pc;
  return walk.count < walk.calls.size() ? _URC_NO_REASON : _URC_END_OF_STACK;
}

} // namespace

std::string format_frame(const TraceFrame& frame) {
  char address[32];
  std::snprintf(address, sizeof address, "0x%llx", static_cast<unsigned long long>(frame.address));
  if (frame.name.empty())
    return std::string("  at ") + address + " (no name)\n";
  std::string out = "  at " + source_name(frame.name);
  if (frame.line != 0) {
    out += " (" + frame.file + ":" + std::to_string(frame.line) + ")";
  }
  return out + "\n";
}

void set_running_coroutine(const void* coroutine, std::string (*describe)(const void*)) {
  t_coroutine = coroutine;
  t_describe_coroutine = describe;
}

const void* running_coroutine() noexcept {
  return t_coroutine;
}

std::string format_place(const CallPlace& place) {
#if defined(__linux__)
  return format_frame(ProgramSymbols().describe(place));
#else
  TraceFrame frame;
  frame.address = place.code;
  if (place.function != nullptr)
    frame.name = place.function;
  return format_frame(frame);
#endif
}

std::size_t capture_calls(std::span<CallPlace> room) noexcept {
#if defined(__linux__)
  if (room.empty())
    return 0;
  Walk walk{.calls = room};
  _Unwind_Backtrace(record_frame, &walk);
  return walk.count;
#else
  (void)room;
  return 0;
#endif
}

std::string format_calls(std::span<const CallPlace> calls) {
  std::string text;
#if defined(__linux__)
  const ProgramSymbols symbols;
  bool started = false;
  bool after_main = false;
  std::string unnamed;
  for (const CallPlace& call : calls) {
    TraceFrame frame = symbols.describe(call);
    if (!started) {
      // The trap's own frames, in the runtime, come first.
      if (frame.name.empty() || is_runtime_symbol(frame.name))
        continue;
      started = true;
    }
    // The program's entry, or a coroutine's, ends its calls. In an executable the C entry `main`
    // calls the program's, `__slang_main`.
    if (frame.name == "__slang_run" || is_runtime_symbol(frame.name) ||
        (frame.name == "main" && after_main))
      break;
    after_main = frame.name == "__slang_main";
    // What the compiler makes around a coroutine or a test, other than the program's `main`, is not
    // part of what the program wrote.
    if (frame.name.starts_with("__") && !after_main)
      continue;
    // Frames without a name, such as C code that the program called, are shown only between frames
    // of the program, not past its end.
    if (frame.name.empty()) {
      unnamed += format_frame(frame);
      continue;
    }
    text += unnamed;
    unnamed.clear();
    text += format_frame(frame);
  }
#else
  (void)calls;
#endif
  return text;
}

void print_trace(std::FILE* out) {
  std::array<CallPlace, 128> calls;
  std::string text = format_calls(std::span(calls).first(capture_calls(calls)));
  if (text.empty())
    return;
  if (t_coroutine != nullptr)
    text += t_describe_coroutine(t_coroutine);
  std::fputs(text.c_str(), out);
}

} // namespace slang::rt
