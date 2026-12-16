/// @file
/// @brief Reporting a stack that is full.

#ifndef SLANG_RUNTIME_RT_STACK_H
#define SLANG_RUNTIME_RT_STACK_H

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Makes the program stop with `RT0017` when the stack of the calling
///        thread is full, rather than with a bare `SIGSEGV`.
///
/// Every thread that runs code of the program calls it once. Other invalid
/// accesses go on to the handler that was there before.
void slang_rt_stack_watch(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_STACK_H
