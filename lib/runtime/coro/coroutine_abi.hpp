/// @file
/// @brief Makes the functions that compiled coroutines call from a WaitOperation.
#ifndef SLANG_RUNTIME_CORO_COROUTINE_ABI_HPP
#define SLANG_RUNTIME_CORO_COROUTINE_ABI_HPP

#include "wait_operation.hpp"

#include "slang/runtime/rt_coro.h"

#include <cstdint>

/// Defines the functions for coroutines of an operation that takes the arguments in
/// parentheses. `Result` is what the operation gives. The place of the wait is one byte
/// before the return address, which lies inside the call and so has its line.
#define SLANG_DEFINE_IN_COROUTINE(name, Operation, Result, parameters, ...)            \
    int32_t name##_start(void* storage, SlangTask* task, SLANG_EACH parameters)        \
    {                                                                                  \
        auto& running = *reinterpret_cast<::slang::rt::Task*>(task);                   \
        running.private_.wait_reason.place =                                           \
            reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - 1;         \
        return ::slang::rt::start_in_coroutine<Operation>(storage, running,            \
                                                          __VA_ARGS__);                \
    }                                                                                  \
    int32_t name##_finish(void* storage, void* out)                                    \
    {                                                                                  \
        return ::slang::rt::finish_in_coroutine<Operation>(                            \
            storage, static_cast<Result*>(out));                                       \
    }
/// @brief Takes the parentheses off a list of parameters.
#define SLANG_EACH(...) __VA_ARGS__

#endif // SLANG_RUNTIME_CORO_COROUTINE_ABI_HPP
