/// @file
/// @brief Reporting a stack that is full.
///
/// Below each stack the system keeps pages that nobody may touch. Compiled
/// functions touch every page of a large frame in order, so a stack that grows
/// too far always hits them, close to the stack pointer.

#include "slang/runtime/rt_stack.h"

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string_view>

#include <ucontext.h>
#include <unistd.h>

namespace {

/// Room for the handler: what the system saves, and that of a sanitizer.
constexpr std::size_t kHandlerStackBytes = std::size_t{64} * 1024;
/// How far from the stack pointer an access still counts as one of the stack.
constexpr std::uintptr_t kNearBytes = std::uintptr_t{64} * 1024;

/// What handled SIGSEGV before.
struct sigaction g_previous {};

/// @brief Reads the stack pointer at the time of a signal.
/// @param context Third argument of the signal handler.
/// @return The stack pointer, or 0 when this processor is not known.
std::uintptr_t stack_pointer(const void* context) noexcept
{
    const auto& machine = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__linux__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(machine.gregs[REG_RSP]);
#elif defined(__linux__) && defined(__aarch64__)
    return static_cast<std::uintptr_t>(machine.sp);
#else
    (void)machine;
    return 0;
#endif
}

/// @brief Stops the program when the stack is full; else restores the handler
///        before this one, which gets the signal when the access is repeated.
void on_invalid_access(int /*signal*/, siginfo_t* info, void* context)
{
    const auto at = reinterpret_cast<std::uintptr_t>(info->si_addr);
    const std::uintptr_t sp = stack_pointer(context);
    const bool is_near =
        sp != 0 && (at < sp ? sp - at : at - sp) <= kNearBytes;
    if (!is_near) {
        ::sigaction(SIGSEGV, &g_previous, nullptr);
        return;
    }
    // Only what is safe in a signal handler: no formatting, no allocation.
    constexpr std::string_view message =
        "panic[RT0017]: stack overflow: calls are nested too deeply, or local "
        "arrays are too large\n";
    (void)!::write(STDERR_FILENO, message.data(), message.size());
    std::abort();
}

/// @brief A second stack for the handler, as long as its thread runs.
class HandlerStack {
public:
    HandlerStack()
    {
        stack_t current{};
        // A sanitizer may have made one already.
        if (::sigaltstack(nullptr, &current) != 0 ||
            (current.ss_flags & SS_DISABLE) == 0)
            return;
        memory_.reset(static_cast<unsigned char*>(
            std::malloc(kHandlerStackBytes)));
        if (memory_ == nullptr)
            return;
        stack_t own{};
        own.ss_sp = memory_.get();
        own.ss_size = kHandlerStackBytes;
        ::sigaltstack(&own, nullptr);
    }
    ~HandlerStack()
    {
        if (memory_ == nullptr)
            return;
        stack_t none{};
        none.ss_flags = SS_DISABLE;
        ::sigaltstack(&none, nullptr);
    }
    HandlerStack(const HandlerStack&) = delete;
    HandlerStack& operator=(const HandlerStack&) = delete;

private:
    struct Free {
        void operator()(unsigned char* p) const noexcept { std::free(p); }
    };
    std::unique_ptr<unsigned char, Free> memory_;
};

} // namespace

/// @cond
extern "C" {

void slang_rt_stack_watch(void)
{
    static thread_local const HandlerStack stack;
    static std::once_flag installed;
    std::call_once(installed, [] {
        struct sigaction action {};
        action.sa_sigaction = &on_invalid_access;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        ::sigemptyset(&action.sa_mask);
        ::sigaction(SIGSEGV, &action, &g_previous);
    });
}

} // extern "C"
/// @endcond
