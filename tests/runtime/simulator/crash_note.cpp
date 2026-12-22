/// @file
/// @brief Printing which run to repeat when the program dies.

#include "crash_note.hpp"

#include "slang/support/compiler.h"

#include <cstdio>
#include <utility>

#if SLANG_HAS_ASAN
#include <sanitizer/common_interface_defs.h>
#endif

namespace slang::rt::sim {

CrashNote* CrashNote::active_ = nullptr;

CrashNote::CrashNote(std::function<std::string()> write_note)
    : write_note_(std::move(write_note))
{
    active_ = this;
#if SLANG_HAS_ASAN
    __sanitizer_set_death_callback(&CrashNote::print);
#endif
    // Without AddressSanitizer a bad access is not caught here: the handler would need
    // a stack of its own, and such a build is not the one that looks for bugs.
    struct sigaction action {};
    action.sa_handler = &CrashNote::on_abort;
    ::sigemptyset(&action.sa_mask);
    ::sigaction(SIGABRT, &action, &previous_abort_);
}

CrashNote::~CrashNote()
{
    ::sigaction(SIGABRT, &previous_abort_, nullptr);
#if SLANG_HAS_ASAN
    __sanitizer_set_death_callback(nullptr);
#endif
    active_ = nullptr;
}

/// Not safe in a signal handler by the letter, since it allocates. The program is lost
/// anyway, and only one thread of the system runs, so at worst the note is missing.
void CrashNote::print()
{
    const CrashNote* const note = std::exchange(active_, nullptr);
    if (note != nullptr)
        std::fprintf(stderr, "%s\n", note->write_note_().c_str());
}

void CrashNote::on_abort(int signal)
{
    print();
    // Returning from the handler lets abort() end the program as usual
    ::signal(signal, SIG_DFL);
}

} // namespace slang::rt::sim
