/// @file
/// @brief What a run of the simulator can find.
#ifndef SLANG_TESTS_SIMULATOR_FINDING_HPP
#define SLANG_TESTS_SIMULATOR_FINDING_HPP

#include <string>

namespace slang::rt::sim {

/// @brief Kinds of bugs, for tests that expect a certain one.
enum class FindingKind {
    Deadlock,         ///< Every thread waits, and no deadline is left.
    StepLimit,        ///< The run did not end: threads keep each other busy.
    CheckFailed,      ///< A SIM_CHECK was false.
    LockMisuse,       ///< Released without holding it, taken twice, or destroyed in use.
    SignalMisuse,     ///< Two threads sleep on one signal, or it is destroyed under one.
    ThreadMisuse,     ///< A thread was never joined, or joined twice.
    NotDeterministic, ///< The scenario itself is at fault: something outlives a run.
    BadReplay,        ///< The text that names the run to repeat is not understood.
};

/// @brief One bug.
struct Finding {
    FindingKind kind;    ///< What sort of bug.
    std::string message; ///< What happened, for people.
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_FINDING_HPP
