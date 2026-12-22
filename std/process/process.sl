/// @file std/process/process.sl
/// @brief Running other programs, and the running program itself: its number, its end,
/// requests to stop, and how much processor time it used.

import std.collections;
import std.io;
import std.time;

extern "C" fun slang_rt_os_cpu_time(user: *mut i64, system: *mut i64);
extern "C" fun slang_rt_io_close(io: RawPtr);
extern "C" fun slang_rt_io_try_read(io: RawPtr, buf: RawPtr, len: i64, seen: *mut u32) -> i64;
extern "C" fun slang_rt_exit_wait_set(longest_ns: i64, report_after_ns: i64, detail: i32);
extern "C" fun slang_rt_process_id() -> i64;
extern "C" fun slang_rt_process_exit(status: i32);
extern "C" fun slang_rt_process_watch_stops(requests: *mut RawPtr) -> i32;
@[suspends]
extern "C" fun slang_rt_io_wait(io: RawPtr, side: i32, seen: u32);

/// Processor time of all threads of the process, split by where it was spent.
pub struct CpuTime {
    /// Time spent running the program itself.
    pub user: time.Duration;
    /// Time the system spent working for the program, as reading files.
    pub system: time.Duration;

    /// Both together.
    pub fun total(self: *Self) -> time.Duration { return self.user + self.system; }
}

/// The processor time that the process has used so far, by all its threads.
/// There is none per coroutine, as coroutines move between threads.
@[unsafe]
pub fun cpu_time() -> CpuTime {
    var user: i64 = 0;
    var system: i64 = 0;
    slang_rt_os_cpu_time(user.&mut, system.&mut);
    return CpuTime.{ user: time.nanos(user), system: time.nanos(system) };
}

/// The number that the system has given to this process.
@[unsafe]
pub fun id() -> i64 { return slang_rt_process_id(); }

/// Ends the program at once with an exit status. What was printed is written first, but
/// no destructor runs: files may miss what a `BufWriter` still holds. Returning from
/// `main` is the better way out where that is possible.
@[unsafe]
pub fun exit(status: i32) { slang_rt_process_exit(status); }

/// How much is told about the coroutines that keep the program from ending.
pub enum ExitDetail {
    /// How many there are.
    Count,
    /// Also where each was started, and what it waits for.
    List,
    /// Also the calls that each is in.
    Calls,
}

/// Sets what happens when coroutines still run after `main` has returned. They are
/// cancelled, and the program waits for their destructors, but for at most `limit`. Then it
/// ends without them. Who takes longer than `report_after` is reported on standard error.
///
/// Whoever starts the program can choose differently, with `SLANG_EXIT_TIMEOUT_MS`,
/// `SLANG_EXIT_REPORT_MS` and `SLANG_EXIT_DETAIL`. Ctrl-C ends the wait at any time.
@[unsafe]
pub fun set_exit_wait(limit: time.Duration = time.seconds(5), report_after: time.Duration = time.seconds(3), detail: ExitDetail = ExitDetail.List) {
    const number: i32 = match detail { ExitDetail.Count => 0, ExitDetail.List => 1, ExitDetail.Calls => 2, };
    slang_rt_exit_wait_set(limit.nanos(), report_after.nanos(), number);
}

/// Who asks the program to end.
pub enum StopRequest {
    /// Somebody has pressed Ctrl-C.
    Interrupt,
    /// The system, or another program with `kill` or `Child.stop`.
    Terminate,
}

/// From now on the program is not ended by such a request, but receives it here, and
/// ends when it is ready to. Works once; after that it fails with `AlreadyExists`.
@[unsafe]
pub fun stop_requests() -> Result![Chan![StopRequest], io.IoError] {
    var handle: RawPtr = 0 as RawPtr;
    const error = slang_rt_process_watch_stops(handle.&mut);
    if error != 0 {
        return Result.Err(io.io_error_from_errno(error));
    }
    // Room for some, so that a program that is busy misses none.
    const requests = Chan![StopRequest](cap: 16);
    cor pass_stops_on(StopPipe.{ handle: handle }, requests.dup());
    return Result.Ok(move requests);
}

@[coroutines(any)]
struct StopPipe {
    handle: RawPtr;

    @[unsafe]
    pub fun drop(self: *mut Self) { slang_rt_io_close(self.handle); }
}

/// What a try gives when it is worth to wait and try again; SLANG_IO_NOT_NOW.
const NOT_NOW: i64 = -9223372036854775807 - 1;
const READ_SIDE: i32 = 0;

@[unsafe]
fun pass_stops_on(from: StopPipe, to: Chan![StopRequest]) {
    var kind: u8 = 0;
    var seen: u32 = 0;
    for {
        const n = slang_rt_io_try_read(from.handle, kind.&mut as RawPtr, 1, seen.&mut);
        if n == 1 {
            to <- if kind == 0 { yield StopRequest.Interrupt; } else { yield StopRequest.Terminate; };
        } else if n == NOT_NOW {
            slang_rt_io_wait(from.handle, READ_SIDE, seen);
        } else {
            return;
        }
    }
}
