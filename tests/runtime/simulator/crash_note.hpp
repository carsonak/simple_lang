/// @file
/// @brief Says which run to repeat when the program dies in the middle of one.
///
/// A use after free ends the program inside AddressSanitizer, and a failed assertion in
/// abort(). Neither returns to explore.cpp, so the note is printed on the way out.
#ifndef SLANG_TESTS_SIMULATOR_CRASH_NOTE_HPP
#define SLANG_TESTS_SIMULATOR_CRASH_NOTE_HPP

#include <csignal>
#include <functional>
#include <string>

namespace slang::rt::sim {

/// @brief While it lives, a crash prints a note. One at a time.
class CrashNote {
public:
    /// @brief Starts to watch.
    /// @param write_note Makes the text, at the time of the crash.
    explicit CrashNote(std::function<std::string()> write_note);
    /// @brief Stops watching and puts back what handled crashes before.
    ~CrashNote();

    CrashNote(const CrashNote&) = delete;
    CrashNote& operator=(const CrashNote&) = delete;

private:
    static void print();
    static void on_abort(int signal);

    static CrashNote* active_;
    std::function<std::string()> write_note_;
    struct sigaction previous_abort_{};
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_CRASH_NOTE_HPP
