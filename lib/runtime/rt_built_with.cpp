/// @file
/// @brief A name that says with which options this runtime was built.
///
/// An object made with `slangc build --emit=obj` refers to the name that fits its own options, so
/// that linking it with another runtime fails.

/// The build gives the runtimes for `--asan` and `--race` names of their own.
#ifndef SLANG_RT_BUILT_WITH
#define SLANG_RT_BUILT_WITH slang_rt_built_without_sanitizer
#endif

/// Only its name matters.
extern "C" const char SLANG_RT_BUILT_WITH = 0;
