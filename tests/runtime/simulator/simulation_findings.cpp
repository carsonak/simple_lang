/// @file
/// @brief Ending a run with a finding, and describing the state of its threads.

#include "simulation.hpp"

#include "slang/support/compiler.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <utility>

#if SLANG_HAS_ASAN
#include <sanitizer/common_interface_defs.h>
#endif

namespace slang::rt::sim {

namespace {

std::string address_text(const void* object)
{
    char text[2 + 16 + 1];
    std::snprintf(text, sizeof text, "0x%" PRIxPTR,
                  reinterpret_cast<std::uintptr_t>(object));
    return text;
}

} // namespace

void Simulation::fail(FindingKind kind, const std::string& message)
{
    end_run_with({kind, "thread " + std::to_string(current_) + " " + message + "\n" +
                            describe_threads()});
}

void Simulation::end_run_with(Finding finding)
{
    finding_ = std::move(finding);
    while (true) {
        Fiber::switch_to(*threads_[current_].fiber, host_);
        print_stack_if_asked();
    }
}

void Simulation::print_stacks()
{
#if SLANG_HAS_ASAN
    // Each thread is entered once more, prints itself and comes back
    prints_stacks_ = true;
    active_ = this;
    for (std::size_t i = 0; i < threads_.size(); ++i) {
        if (!threads_[i].has_begun || threads_[i].state == ThreadState::Ended)
            continue;
        std::fprintf(stderr, "Stack of thread %zu:\n", i);
        current_ = static_cast<ThreadIndex>(i);
        Fiber::switch_to(host_, *threads_[i].fiber);
    }
    active_ = nullptr;
    prints_stacks_ = false;
#endif
}

void Simulation::print_stack_if_asked()
{
#if SLANG_HAS_ASAN
    while (prints_stacks_) {
        __sanitizer_print_stack_trace();
        Fiber::switch_to(*threads_[current_].fiber, host_);
    }
#endif
}

std::string Simulation::describe_wait(const SimulatedThread& thread) const
{
    std::string text;
    switch (thread.waits_for.kind) {
    case WaitKind::Nothing: return "waits";
    case WaitKind::Time: text = "lets time pass"; break;
    case WaitKind::Thread:
        text = "waits for the end of thread " + std::to_string(thread.waits_for.thread);
        break;
    case WaitKind::Signal:
        text = "sleeps on the signal " + address_text(thread.waits_for.object);
        break;
    case WaitKind::Lock: {
        const std::uint32_t holder =
            *static_cast<const std::uint32_t*>(thread.waits_for.object);
        text = "waits for the lock " + address_text(thread.waits_for.object);
        text += holder == 0 ? ", which is free"
                            : ", which thread " + std::to_string(holder - 1) + " holds";
        break;
    }
    }
    if (thread.deadline_ns != kNoDeadline)
        text += ", at most " + std::to_string(thread.deadline_ns - now_ns_) + " ns longer";
    return text;
}

std::string Simulation::describe_threads() const
{
    std::string text;
    for (std::size_t i = 0; i < threads_.size(); ++i) {
        const SimulatedThread& thread = threads_[i];
        text += "  thread " + std::to_string(i) + " ";
        switch (thread.state) {
        case ThreadState::Ended: text += "has ended"; break;
        case ThreadState::Waiting: text += describe_wait(thread); break;
        case ThreadState::Ready:
            if (i == current_)
                text += "runs";
            else
                text += thread.has_begun ? "can go on" : "has not begun";
            break;
        }
        text += '\n';
    }
    return text;
}

} // namespace slang::rt::sim
