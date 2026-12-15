/// @file
/// @brief Macros for compiler extensions: each expands to the extension where
///        the compiler has it, and to nothing elsewhere. Usable from C and C++.
/// @note Ask for the feature, never for the compiler's name or version. Add a
///       macro only together with its first use.

#ifndef SLANG_SUPPORT_COMPILER_H
#define SLANG_SUPPORT_COMPILER_H

/// @brief `1` when the compiler knows the GNU attribute @p name, else `0`.
#if defined(__has_attribute)
#define SLANG_HAS_ATTRIBUTE(name) __has_attribute(name)
#else
#define SLANG_HAS_ATTRIBUTE(name) 0
#endif

/// @brief `1` when the compiler reports the language feature @p name, else `0`.
#if defined(__has_feature)
#define SLANG_HAS_FEATURE(name) __has_feature(name)
#else
#define SLANG_HAS_FEATURE(name) 0
#endif

/// @brief `1` when this file is compiled with AddressSanitizer, else `0`.
/// @note GCC defines a macro for it; Clang before 22 only reports a feature.
#if defined(__SANITIZE_ADDRESS__) || SLANG_HAS_FEATURE(address_sanitizer)
#define SLANG_HAS_ASAN 1
#else
#define SLANG_HAS_ASAN 0
#endif

/// @brief The returned block has as many bytes as the argument at @p pos says
///        (counted from 1), so that accesses past its end can be reported.
#if SLANG_HAS_ATTRIBUTE(alloc_size)
#define SLANG_ALLOC_SIZE(pos) __attribute__((alloc_size(pos)))
#else
#define SLANG_ALLOC_SIZE(pos)
#endif

/// @brief The function reads (`read_only`) or writes (`write_only`) memory at
///        the pointer argument @p ptr_pos, whose size is argument @p size_pos.
#if SLANG_HAS_ATTRIBUTE(access)
#define SLANG_ACCESS(mode, ptr_pos, size_pos)                                  \
    __attribute__((access(mode, ptr_pos, size_pos)))
#else
#define SLANG_ACCESS(mode, ptr_pos, size_pos)
#endif

/// @brief The result refers to the object it is called on, and must not
///        outlive it. Placed after the parameter list and its qualifiers.
#if defined(__cplusplus) && defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::lifetimebound)
#define SLANG_LIFETIMEBOUND [[clang::lifetimebound]]
#endif
#endif
#if !defined(SLANG_LIFETIMEBOUND)
#define SLANG_LIFETIMEBOUND
#endif

#endif // SLANG_SUPPORT_COMPILER_H
