/// @file
/// @brief Walks from frame to frame.

#include "call_places.hpp"

#include "turn_hooks.hpp"
#include "worker.hpp"

#include <string_view>

namespace slang::rt {

std::size_t callers_of(const FrameHeader& innermost, std::span<CallPlace> room) noexcept
{
    std::size_t count = 0;
    for (const FrameHeader* frame = innermost.caller;
         frame != nullptr && count < room.size(); frame = frame->caller) {
        // A coroutine that has stopped begins with the address of its code.
        const auto code = *static_cast<const std::uintptr_t*>(frame->handle);
        room[count++] = {
            .code = code, .function = frame->function_name, .line = frame->call_line};
    }
    return count;
}

std::vector<CallPlace> calls_that_led_here(std::uintptr_t operation)
{
    const Worker* const worker = Worker::current();
    const Task* const task = worker != nullptr ? worker->running_task() : nullptr;
    std::vector<CallPlace> calls(kMostCalls);
    if (task == nullptr) {
        calls.resize(capture_calls_of_this_thread(calls));
        return calls;
    }
    const FrameHeader& innermost = *task->private_.frame;
    calls.front() = {.code = operation, .function = innermost.function_name};
    calls.resize(1 + callers_of(innermost, std::span(calls).subspan(1)));
    return calls;
}

std::string describe_places(std::span<const CallPlace> calls)
{
    std::string text;
    for (const CallPlace& call : calls)
        text += describe_place(call);
    return text;
}

std::size_t count_until_program(std::span<const CallPlace> calls) noexcept
{
    std::size_t count = 0;
    while (count < calls.size()) {
        const char* const function = calls[count++].function;
        if (function == nullptr || !std::string_view(function).starts_with("std."))
            break;
    }
    return count;
}

} // namespace slang::rt
