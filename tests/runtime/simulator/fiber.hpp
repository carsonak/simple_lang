/// @file
/// @brief A stack that can be left and entered again: what a simulated thread runs on.
///
/// Purpose: switching between simulated threads without the kernel, so that the
/// simulator alone decides who runs. Only simulation.cpp uses it.
///
/// Always holds: exactly one fiber runs, on the one thread of the test program.
/// AddressSanitizer is told about each switch, so it knows the bounds of the stack
/// in use and still finds stack memory used after a function returned.
///
/// Rejected: `swapcontext` where it can be avoided. It enters the kernel each time to
/// set the signal mask, and under AddressSanitizer it prints a warning and forgets what
/// is known about the whole stack. It remains for processors without a switch in fiber.cpp.
#ifndef SLANG_TESTS_SIMULATOR_FIBER_HPP
#define SLANG_TESTS_SIMULATOR_FIBER_HPP

#include <cstddef>

#if !defined(__x86_64__) && !defined(SLANG_SIM_USE_UCONTEXT)
/// Defined where fiber.cpp has no switch of its own. Define it to compare the two.
#define SLANG_SIM_USE_UCONTEXT
#endif

#if defined(SLANG_SIM_USE_UCONTEXT)
#include <ucontext.h>
#endif

namespace slang::rt::sim {

/// @brief A stack and the place where it was left.
class Fiber {
public:
    /// @brief What a fiber runs. It must never return.
    using Entry = void (*)();

    /// @brief Stands for the stack that the test program itself runs on.
    Fiber();
    /// @brief Makes a stack; @p entry begins with the first switch to it.
    /// @param entry Function that never returns.
    explicit Fiber(Entry entry);
    /// @brief Frees the stack. What still lives on it is forgotten, not destroyed.
    ~Fiber();

    Fiber(const Fiber&) = delete;
    Fiber& operator=(const Fiber&) = delete;

    /// @brief Leaves the running fiber and goes on where @p to was left.
    /// @param from The fiber that runs now. The call returns when it is entered again.
    /// @param to The fiber to enter, not @p from.
    static void switch_to(Fiber& from, Fiber& to);

private:
    static void first_entry();

    void* mapping_ = nullptr;
    void* stack_bottom_ = nullptr;
    std::size_t stack_bytes_ = 0;
    /// Where AddressSanitizer, if in use, keeps the locals of a fiber that does not run.
    [[maybe_unused]] void* fake_stack_ = nullptr;
    Entry entry_ = nullptr;
#if defined(SLANG_SIM_USE_UCONTEXT)
    ucontext_t context_{};
#else
    void* stack_pointer_ = nullptr;
#endif
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_FIBER_HPP
