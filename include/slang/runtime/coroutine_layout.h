/// @file
/// @brief Places and numbers that compiled coroutines and the runtime agree on.
///
/// Compiled code sets a few fields of frames and tasks itself, because a call into the runtime at
/// every call of a coroutine function would cost more than the call. Everything else goes through
/// the functions of `rt_coro.h`. The runtime checks each number here against its own structures
/// when it is compiled, so a change on one side only does not build.
#ifndef SLANG_RUNTIME_COROUTINE_LAYOUT_H
#define SLANG_RUNTIME_COROUTINE_LAYOUT_H

/// @name Head of each frame, in bytes from its start
/// @{
#define SLANG_FRAME_HANDLE 0                ///< What resumes and destroys the frame.
#define SLANG_FRAME_CALLER 8                ///< Frame of the calling function, or null.
#define SLANG_FRAME_TASK 16                 ///< The task that it runs in.
#define SLANG_FRAME_FUNCTION_NAME 24        ///< Name of the function, for reports.
#define SLANG_FRAME_CALLEE_WAS_CANCELLED 32 ///< Whether the function it called was cancelled.
#define SLANG_FRAME_CALL_LINE 36            ///< Line of the call that is running.
#define SLANG_FRAME_HEADER_BYTES 40         ///< Size of all of these.
#define SLANG_FRAME_HEADER_ALIGN 8          ///< Alignment of all of these.
/// @}

/// @name Start of a task
/// @{
#define SLANG_TASK_FRAME 0       ///< The frame to run next.
#define SLANG_TASK_STOP_REASON 8 ///< Why the last one gave control back.
/// @}

/// @name Why a function gives control back, for SLANG_TASK_STOP_REASON
/// @{
#define SLANG_STOP_SWITCH_FRAME 1 ///< To call a function, or to return to its caller.
#define SLANG_STOP_YIELDS 2       ///< To let others run.
#define SLANG_STOP_ENDS 3         ///< The task has ended.
/// @}

/// Room that a function keeps in its frame for one operation that may wait.
#define SLANG_WAIT_OPERATION_BYTES 128
/// Alignment of that room.
#define SLANG_WAIT_OPERATION_ALIGN 16

/// @name One arm of a `select`, in bytes from its start
/// @{
#define SLANG_SELECT_ARM_VALUE 24     ///< Where the value is, or goes.
#define SLANG_SELECT_ARM_SUCCEEDED 37 ///< Whether a value was sent or received.
#define SLANG_SELECT_ARM_CHANNEL 40   ///< The channel.
#define SLANG_SELECT_ARM_IS_SEND 48   ///< 1 to send, 0 to receive.
#define SLANG_SELECT_ARM_BYTES 56     ///< Size of an arm.
#define SLANG_SELECT_ARM_ALIGN 8      ///< Alignment of an arm.
/// @}

#endif // SLANG_RUNTIME_COROUTINE_LAYOUT_H
