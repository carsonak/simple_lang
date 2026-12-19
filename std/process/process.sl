/// @file std/process/process.sl
/// @brief The running process: how much processor time it used.

import std.time;

extern "C" fun slang_rt_os_cpu_time(user: *mut i64, system: *mut i64);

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
