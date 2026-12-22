/// @file
/// @brief Places and numbers that compiled coroutines and the runtime agree on.
///
/// Compiled code sets a few fields of frames and tasks itself, because a call into the
/// runtime at every call of a coroutine function would cost more than the call. Everything
/// else goes through the functions of `rt_coro.h`. The runtime checks each number here
/// against its own structures when it is compiled, so a change on one side only does not
/// build.
#ifndef SLANG_RUNTIME_COROUTINE_LAYOUT_H
#define SLANG_RUNTIME_COROUTINE_LAYOUT_H

/// @name Head of each frame, in bytes from its start
/// @{
#define SLANG_FRAME_HANDLE 0
#define SLANG_FRAME_CALLER 8
#define SLANG_FRAME_TASK 16
#define SLANG_FRAME_FUNCTION_NAME 24
#define SLANG_FRAME_CALLEE_WAS_CANCELLED 32
#define SLANG_FRAME_CALL_LINE 36
#define SLANG_FRAME_HEADER_BYTES 40
/// @}

/// @name Start of a task
/// @{
#define SLANG_TASK_FRAME 0
#define SLANG_TASK_STOP_REASON 8
/// @}

/// @name Why a function gives control back, for SLANG_TASK_STOP_REASON
/// @{
#define SLANG_STOP_SWITCH_FRAME 1
#define SLANG_STOP_YIELDS 2
#define SLANG_STOP_ENDS 3
/// @}

/// Room that a function keeps in its frame for one operation that may wait.
#define SLANG_WAIT_OPERATION_BYTES 128

/// @name One arm of a `select`, in bytes from its start
/// @{
#define SLANG_SELECT_ARM_VALUE 24
#define SLANG_SELECT_ARM_SUCCEEDED 37
#define SLANG_SELECT_ARM_CHANNEL 40
#define SLANG_SELECT_ARM_IS_SEND 48
#define SLANG_SELECT_ARM_BYTES 56
/// @}

#endif // SLANG_RUNTIME_COROUTINE_LAYOUT_H
