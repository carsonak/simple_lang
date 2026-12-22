/// @file
/// @brief Interrupting a thread with a signal.

#include "running_calls.hpp"

#include "sync_layer.hpp"

#include "../rt_trace.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <span>
#include <sys/syscall.h>
#include <unistd.h>

namespace slang::rt {

namespace {

/// Programs hardly use it, and one that comes too late is ignored.
constexpr int kQuestion = SIGURG;
constexpr std::int64_t kLongestAnswerNs = 100'000'000;
constexpr std::int64_t kBetweenLooksNs = 1'000'000;

/// @name What the handler and the asking thread share
/// `g_asked` says whose turn it is: the thread that is asked, kAnswers while that one
/// writes, or kNobody.
/// @{
constexpr std::int64_t kNobody = 0;
constexpr std::int64_t kAnswers = -1;
sync::Atomic<std::int64_t> g_asked{kNobody};
std::array<std::uintptr_t, 64> g_calls;
std::size_t g_call_count = 0;
/// @}

void on_question(int /*signal*/)
{
    const int saved = errno;
    std::int64_t asked = ::syscall(SYS_gettid);
    if (g_asked.compare_exchange_strong(asked, kAnswers)) {
        g_call_count = capture_calls(g_calls);
        g_asked.store(kNobody);
    }
    errno = saved;
}

} // namespace

std::int64_t number_of_this_thread() noexcept { return ::syscall(SYS_gettid); }

std::string calls_of_thread(std::int64_t thread)
{
    if (thread == 0)
        return {};
    struct sigaction action{};
    struct sigaction before{};
    action.sa_handler = on_question;
    action.sa_flags = SA_RESTART | SA_ONSTACK;
    ::sigemptyset(&action.sa_mask);
    if (::sigaction(kQuestion, &action, &before) != 0)
        return {};
    g_call_count = 0;
    g_asked.store(thread);
    const bool is_sent = ::syscall(SYS_tgkill, ::getpid(), thread, kQuestion) == 0;
    const std::int64_t deadline = sync::now_ns() + (is_sent ? kLongestAnswerNs : 0);
    sync::Signal pause; // the handler may not wake anybody
    while (g_asked.load() != kNobody && sync::now_ns() < deadline)
        (void)pause.sleep_until(sync::now_ns() + kBetweenLooksNs);
    // Take the question back, unless the answer is being written.
    std::int64_t asked = thread;
    if (!g_asked.compare_exchange_strong(asked, kNobody))
        while (g_asked.load() != kNobody)
            (void)pause.sleep_until(sync::now_ns() + kBetweenLooksNs);
    (void)::sigaction(kQuestion, &before, nullptr);
    return format_calls(std::span(g_calls).first(g_call_count));
}

} // namespace slang::rt
