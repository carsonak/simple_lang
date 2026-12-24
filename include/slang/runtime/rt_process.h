/// @file
/// @brief Starting other programs, and requests to end this one.
///
/// A started program is a SlangIo that can be read once the program has ended, so waiting for it is
/// waiting for input: slang_rt_process_try_wait(), then slang_rt_io_wait().
#ifndef SLANG_RUNTIME_RT_PROCESS_H
#define SLANG_RUNTIME_RT_PROCESS_H

#include "slang/runtime/rt_io.h"
#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @name What a standard stream of a started program is connected to
/// @{
#define SLANG_STREAM_INHERIT 0 ///< the same as in this program
#define SLANG_STREAM_NULL 1    ///< nothing: empty to read, and what is written is lost
#define SLANG_STREAM_PIPE 2    ///< a pipe to this program
/// @}

/// @name Results of slang_rt_process_start()
/// @{
#define SLANG_PROCESS_NOT_FOUND 1 ///< there is no such program
/// @}

/// @brief Starts a program, searched for in `PATH`. No shell is involved.
///
/// It gets the three standard streams and no other open descriptor, no blocked signals, and the
/// usual reaction to signals; one that this program was started to ignore stays ignored, as `nohup`
/// needs it, except for SIGPIPE.
/// @param words The program and its arguments, each with a 0 byte behind it.
/// @param words_len Bytes of @p words.
/// @param dir Where it runs, or empty for here.
/// @param dir_len Bytes of @p dir.
/// @param streams SLANG_STREAM_* for its input, output, and errors.
/// @param pipes Set to this program's ends of the pipes, null for the others.
/// @param child Set to the handle of the program; slang_rt_io_close() frees it, which neither ends
///        the program nor collects it.
/// @param id Set to its number in the system.
/// @return 0, SLANG_PROCESS_NOT_FOUND, or `-errno`.
int32_t slang_rt_process_start(const uint8_t* words, int64_t words_len, const uint8_t* dir,
                               int64_t dir_len, const int32_t* streams, SlangIo** pipes,
                               SlangIo** child, int64_t* id);
/// @brief Asks how a program has ended, and collects it. Works once.
/// @param child Handle of the program.
/// @param seen Set to what slang_rt_io_wait() needs.
/// @return Its exit status, or 256 plus the signal that ended it; SLANG_IO_NOT_NOW while it runs,
///         or `-errno`.
int64_t slang_rt_process_try_wait(SlangIo* child, uint32_t* seen);
/// @brief Ends a program that was not collected yet.
/// @param child Handle of the program.
/// @param at_once 0 to ask it to end, 1 to end it without asking.
/// @return 0 or `-errno`; 0 also when it has just ended.
int32_t slang_rt_process_end(SlangIo* child, int32_t at_once);

/// @brief The number of this process.
/// @return As the system counts.
int64_t slang_rt_process_id(void);
/// @brief Ends this process at once. Prints what was not printed yet; runs no destructors.
/// @param status Exit status.
void slang_rt_process_exit(int32_t status) __attribute__((noreturn));
/// @brief From now on, requests to end this program do not end it but can be read.
/// @param requests Set to a handle that gives one byte for each: 0 for an interrupt from the
///        keyboard, 1 for the system's request. Closing it does not undo this.
/// @return 0, or `-errno`.
int32_t slang_rt_process_watch_stops(SlangIo** requests);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_PROCESS_H
