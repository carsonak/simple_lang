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

#include <ucontext.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#include <unistd.h>

/// @brief ThreadSanitizer's note of each call, in programs built with `--race`.
/// @param caller Where the call came from.
extern "C" [[gnu::weak]] void __tsan_func_entry(void* caller);

/// For functions that run when ThreadSanitizer has no room to note a call: they
/// must not be noted either, and call nothing that is.
#if defined(__clang__)
#define SLANG_RT_UNWATCHED [[clang::disable_sanitizer_instrumentation]]
#else
#define SLANG_RT_UNWATCHED [[gnu::no_sanitize("thread")]]
#endif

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
SLANG_RT_UNWATCHED std::uintptr_t stack_pointer(const void* context) noexcept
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

/// @brief Tells whether ThreadSanitizer failed to note one more call.
///
/// It has room for 65536 nested calls, which small frames reach before the
/// stack is full. What is behind that room differs from run to run.
/// @param context Third argument of the signal handler.
/// @return `false` when the processor is not known, too.
SLANG_RT_UNWATCHED bool is_noting_call(const void* context) noexcept
{
    // Longer than the function, shorter than the way to others that write.
    constexpr std::uintptr_t kLength = 96;
    const auto start = reinterpret_cast<std::uintptr_t>(&__tsan_func_entry);
    const auto& machine = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__linux__) && defined(__x86_64__)
    const auto pc = static_cast<std::uintptr_t>(machine.gregs[REG_RIP]);
#elif defined(__linux__) && defined(__aarch64__)
    const auto pc = static_cast<std::uintptr_t>(machine.pc);
#else
    (void)machine;
    const std::uintptr_t pc = 0;
#endif
    return start != 0 && pc >= start && pc - start < kLength;
}

/// @brief Stops the program when the stack is full; else restores the handler
///        before this one, which gets the signal when the access is repeated.
SLANG_RT_UNWATCHED void on_invalid_access(int /*signal*/, siginfo_t* info,
                                          void* context)
{
    const auto at = reinterpret_cast<std::uintptr_t>(info->si_addr);
    const std::uintptr_t sp = stack_pointer(context);
    const bool is_near =
        sp != 0 && (at < sp ? sp - at : at - sp) <= kNearBytes;
    if (!is_near && !is_noting_call(context)) {
        ::sigaction(SIGSEGV, &g_previous, nullptr);
        return;
    }
    // Only what is safe in a signal handler: no formatting, no allocation.
    constexpr char message[] =
        "panic[RT0017]: stack overflow: calls are nested too deeply, or local "
        "arrays are too large\n";
#if defined(__linux__)
    // ThreadSanitizer replaces write() and abort() with functions of its own.
    (void)::syscall(SYS_write, STDERR_FILENO, message, sizeof message - 1);
    // It also blocks every signal while a handler runs.
    constexpr std::uint64_t kAbort = std::uint64_t{1} << (SIGABRT - 1U);
    (void)::syscall(SYS_rt_sigprocmask, SIG_UNBLOCK, &kAbort, nullptr,
                    sizeof kAbort);
    (void)::syscall(SYS_tgkill, ::syscall(SYS_getpid), ::syscall(SYS_gettid),
                    SIGABRT);
#else
    (void)!::write(STDERR_FILENO, message, sizeof message - 1);
#endif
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
