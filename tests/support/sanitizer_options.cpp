/// @file
/// @brief Sanitizer settings built into every test program, so that they apply
///        however the test is started.

#include "slang/support/compiler.h"

#if SLANG_HAS_ASAN
/// @brief Turns on the AddressSanitizer checks that are off by default.
/// @return Options in the format of `ASAN_OPTIONS`, which can override them.
extern "C" const char* __asan_default_options()
{
    return "detect_stack_use_after_return=1:"
           "check_initialization_order=1:"
           "strict_init_order=1:"
           "strict_string_checks=1";
}
#endif
