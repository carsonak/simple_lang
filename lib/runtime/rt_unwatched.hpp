/// @file
/// @brief Mark for functions that a signal handler runs.

#ifndef SLANG_LIB_RUNTIME_RT_UNWATCHED_HPP
#define SLANG_LIB_RUNTIME_RT_UNWATCHED_HPP

/// For functions that run when ThreadSanitizer has no room to note a call: they must not be noted
/// either, and call nothing that is.
#if defined(__clang__)
#define SLANG_RT_UNWATCHED [[clang::disable_sanitizer_instrumentation]]
#else
#define SLANG_RT_UNWATCHED [[gnu::no_sanitize("thread")]]
#endif

#endif // SLANG_LIB_RUNTIME_RT_UNWATCHED_HPP
