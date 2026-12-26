/// @file std/process/child.sl
/// @brief Starting a program, and talking to it while it runs.

import std.collections;
import std.io;

extern "C" fun slang_rt_process_start(words: RawPtr, words_len: i64, dir: RawPtr, dir_len: i64, streams: RawPtr, pipes: RawPtr, child: *mut RawPtr, id: *mut i64) -> i32;
extern "C" fun slang_rt_process_try_wait(child: RawPtr, seen: *mut u32) -> i64;
extern "C" fun slang_rt_process_end(child: RawPtr, at_once: i32) -> i32;

/// SLANG_PROCESS_NOT_FOUND
const NO_SUCH_PROGRAM: i32 = 1;
/// slang_rt_process_try_wait() adds this to the number of a signal.
const SIGNALS: i64 = 256;

/// What a standard stream of a started program is connected to.
pub enum Stream {
    /// The same as in this program.
    Inherit,
    /// Nothing: reading gives the end at once, and what is written is lost.
    Null,
    /// A pipe; the `Child` has the other end.
    Pipe,

    fun number(self: *Self) -> i32 {
        return match self.* { Stream.Inherit => 0, Stream.Null => 1, Stream.Pipe => 2, };
    }
}

/// How a program has ended.
pub enum Status {
    /// By itself, with this exit status. 0 means success.
    Exited(i32),
    /// By this signal, as after `kill()` or a crash.
    Killed(i32),

    /// Whether it ended by itself with 0.
    pub fun is_success(self: *Self) -> bool {
        return match self.* { Status.Exited(code) => code == 0, Status.Killed(_) => false, };
    }
}

/// Why a program could not be started, or did not succeed.
pub enum ProcessError {
    /// There is no such program.
    NotFound,
    /// `run`: it ended with another status than 0, or by a signal.
    Failed(Output),
    /// `run`: it was ended because the time was over. Has what it had printed until then.
    TimedOut(Output),
    /// The system did not start it, or could not be asked about it.
    Io(io.IoError),
}

/// A program that was started. It ends with its owner: dropping a `Child` kills the
/// program and waits until it is gone, unless it has ended or was detached.
pub struct Child {
    /// To write to its input, with `Stream.Pipe`. Dropping it is the end of the input.
    pub stdin: Option![io.PipeWriter];
    /// To read its output, with `Stream.Pipe`.
    pub stdout: Option![io.PipeReader];
    /// To read its errors, with `Stream.Pipe`.
    pub stderr: Option![io.PipeReader];
    handle: ChildHandle;
    number: i64;
    end: Option![Status];

    /// Its number in the system.
    pub fun id(self: *Self) -> i64 { return self.number; }

    /// Closes its input, and waits until it has ended. Afterwards gives the same again.
    /// A program that prints more than a pipe holds ends only if somebody reads it.
    pub fun wait(self: *mut Self) -> Result![Status, io.IoError] {
        self.stdin = Option.None;
        match self.end {
            Option.Some(status) => { return Result.Ok(status); },
            Option.None => {},
        }
        const status = self.handle.wait()?;
        self.end = Option.Some(status);
        return Result.Ok(status);
    }

    /// Asks it to end, which it may do later or not at all.
    pub fun stop(self: *mut Self) -> Result![(), io.IoError] {
        if self.end.is_some() { return Result.Ok(()); }
        return self.handle.end(at_once: false);
    }

    /// Ends it at once. `wait` then gives `Status.Killed`.
    pub fun kill(self: *mut Self) -> Result![(), io.IoError] {
        if self.end.is_some() { return Result.Ok(()); }
        return self.handle.end(at_once: true);
    }

    /// Lets it run on, also after the end of this program. Its pipes are closed.
    pub fun detach(self: Self) {
        var child = move self;
        if child.end.is_none() {
            // Somebody has to take note of its end, or the system keeps its number.
            cor see_the_end(child.handle.take());
        }
    }

    pub fun drop(self: *mut Self) {
        if self.end.is_none() and self.handle.is_open() {
            _ = self.kill();
            _ = self.wait();
        }
    }
}

fun see_the_end(handle: ChildHandle) { _ = handle.wait(); }

/// The runtime's handle of a program. Closing it does nothing to the program.
@[coroutines(any)]
struct ChildHandle {
    raw: RawPtr;

    @[unsafe]
    fun is_open(self: *Self) -> bool { return (self.raw as usize) != 0; }

    /// Moves it out of its place.
    @[unsafe]
    fun take(self: *mut Self) -> Self {
        const raw = self.raw;
        self.raw = 0 as RawPtr;
        return ChildHandle.{ raw: raw };
    }

    /// Waits for the end, and collects it. Works once.
    @[unsafe]
    fun wait(self: *Self) -> Result![Status, io.IoError] {
        var seen: u32 = 0;
        for {
            const how = slang_rt_process_try_wait(self.raw, seen.&mut);
            if how >= SIGNALS { return Result.Ok(Status.Killed((how - SIGNALS) as i32)); }
            if how >= 0 { return Result.Ok(Status.Exited(how as i32)); }
            if how != NOT_NOW { return Result.Err(io.io_error_from_errno(how as i32)); }
            slang_rt_io_wait(self.raw, READ_SIDE, seen);
        }
    }

    @[unsafe]
    fun end(self: *Self, at_once: bool) -> Result![(), io.IoError] {
        const error = slang_rt_process_end(self.raw, if at_once { yield 1; } else { yield 0; });
        return if error == 0 { yield Result![(), io.IoError].Ok(()); }
            else { yield Result![(), io.IoError].Err(io.io_error_from_errno(error)); };
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.is_open() { slang_rt_io_close(self.raw); }
    }
}

/// Starts a program, which runs beside this one. `args` has the program, searched for in
/// `PATH`, and what it is given. No shell reads them, so spaces, quotes, and `;` in them
/// mean nothing. It runs in the directory `dir`, or in the current one if that is empty.
///
/// It gets its three standard streams, but no other file that this program has open.
@[unsafe]
pub fun start(args: []str, dir: str = "", stdin: Stream = Stream.Inherit, stdout: Stream = Stream.Inherit, stderr: Stream = Stream.Inherit) -> Result![Child, ProcessError] {
    if args.len() == 0 { return Result.Err(ProcessError.Io(io.IoError.InvalidInput)); }
    var words = collections.ByteBuf();
    for arg <- args {
        // It would end there for the system.
        for b <- arg as []u8 {
            if b == 0 { return Result.Err(ProcessError.Io(io.IoError.InvalidInput)); }
        }
        words.extend(arg as []u8);
        words.push_byte(0);
    }
    const streams: [3]i32 = [stdin.number(), stdout.number(), stderr.number()];
    var pipes: [3]RawPtr = [0 as RawPtr, 0 as RawPtr, 0 as RawPtr];
    var handle: RawPtr = 0 as RawPtr;
    var number: i64 = 0;
    const error = slang_rt_process_start(slice_ptr(words as []u8), words.len() as i64,
        slice_ptr(dir as []u8), dir.len() as i64, streams.& as RawPtr,
        pipes.&mut as RawPtr, handle.&mut, number.&mut);
    if error == NO_SUCH_PROGRAM { return Result.Err(ProcessError.NotFound); }
    if error != 0 { return Result.Err(ProcessError.Io(io.io_error_from_errno(error))); }
    return Result.Ok(Child.{
        stdin: if (pipes[0] as usize) != 0 { yield Option.Some(io.PipeWriter.of_handle(pipes[0])); } else { yield Option.None; },
        stdout: reader_of(pipes[1]),
        stderr: reader_of(pipes[2]),
        handle: ChildHandle.{ raw: handle },
        number: number,
        end: Option.None,
    });
}

@[unsafe]
fun reader_of(pipe: RawPtr) -> Option![io.PipeReader] {
    if (pipe as usize) == 0 { return Option.None; }
    return Option.Some(io.PipeReader.of_handle(pipe));
}
