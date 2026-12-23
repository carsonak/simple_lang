/// @file
/// @brief What the executable of `slangc test` needs at run time.
///
/// Its arguments are the number of the test, the path of a directory that the test may make, and
/// `1` when the first failure ends everything. Each failed check adds a byte to the file with the
/// name of that directory and `.checks`, so that `slangc test` can count them however much the test
/// prints.

#ifndef SLANG_RUNTIME_RT_TEST_H
#define SLANG_RUNTIME_RT_TEST_H

#include "slang/runtime/rt_string.h"
#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Returns which test the program is to run.
/// @return Number in the first argument, or -1 without one.
int64_t slang_rt_test_index(void);

/// @brief Whether this program runs a test.
/// @return 1 after slang_rt_test_index() gave a number, else 0.
int32_t slang_rt_test_is_running(void);

/// @brief Reports a `check` that does not hold. Threads may call it at once.
/// @param text Message, without a line end; it is emptied.
void slang_rt_test_check_failed(SlangString* text);

/// @brief Returns how a test ends.
/// @param status What its function returned, as an exit status.
/// @return @p status, or 1 when a `check` did not hold.
int64_t slang_rt_test_status(int64_t status);

/// @brief Makes the directory of the running test, if it is not there yet.
/// @param out Receives its path; empty when the program was not started by `slangc test`, or the
///            directory cannot be made.
void slang_rt_test_directory(SlangStr* out);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_TEST_H
