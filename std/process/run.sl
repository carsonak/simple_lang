/// @file std/process/run.sl
/// @brief Running a program to its end, and taking what it prints.

import std.collections;
import std.io;
import std.time;

/// What a program has printed, and how it ended.
pub struct Output {
    pub status: Status;
    pub stdout: collections.ByteBuf;
    pub stderr: collections.ByteBuf;

    /// What it has printed, or `IoError.InvalidInput` when that is not UTF-8.
    pub fun stdout_text(self: *Self) -> Result![str, ProcessError] { return text_of(self.stdout as []u8); }

    /// The same for its errors.
    pub fun stderr_text(self: *Self) -> Result![str, ProcessError] { return text_of(self.stderr as []u8); }
}

fun text_of(bytes: []u8) -> Result![str, ProcessError] {
    return match str.from_utf8(bytes) {
        Result.Ok(text) => Result![str, ProcessError].Ok(text),
        Result.Err(_) => Result![str, ProcessError].Err(ProcessError.Io(io.IoError.InvalidInput)),
    };
}

/// Longer than any program runs.
fun no_limit() -> time.Duration { return time.nanos(9223372036854775807); }

/// Runs a program to its end, and gives what it has printed. `args` and `dir` are as for
/// `start`. Its input is empty.
///
/// Anything but an exit status of 0 is an error, so `?` hides no failure. When `timeout`
/// is over, the program is killed. What it prints is kept in memory, whatever its size.
pub fun run(args: []str, dir: str = "", timeout: time.Duration = no_limit()) -> Result![Output, ProcessError] {
    var child = start(args, dir: dir, stdin: Stream.Null, stdout: Stream.Pipe, stderr: Stream.Pipe)?;
    var printed = collections.ByteBuf();
    var errors = collections.ByteBuf();
    const ending = cor read_and_wait(child.&mut, printed.&mut, errors.&mut);
    const in_time: Option![Result![Status, io.IoError]] = match ending.wait_timeout(timeout) {
        Result.Ok(end) => Option.Some(move end),
        Result.Err(late) => { late.cancel(); yield Option.None; },
    };
    const is_late = in_time.is_none();
    const end = match move in_time {
        Option.Some(end) => move end,
        Option.None => kill_and_wait(child.&mut),
    };
    const status = end.map_err(fun(e: io.IoError) -> ProcessError { return ProcessError.Io(e); })?;
    const output = Output.{ status: status, stdout: move printed, stderr: move errors };
    if is_late { return Result.Err(ProcessError.TimedOut(move output)); }
    if not status.is_success() { return Result.Err(ProcessError.Failed(move output)); }
    return Result.Ok(move output);
}

fun kill_and_wait(child: *mut Child) -> Result![Status, io.IoError] {
    child.kill()?;
    return child.wait();
}

/// Reads both at the same time: a program that finds one pipe full waits, and prints no
/// more to the other one either. It may also close them and run on.
fun read_and_wait(child: *mut Child, printed: *mut collections.ByteBuf, errors: *mut collections.ByteBuf) -> Result![Status, io.IoError] {
    const beside = cor read_all(child.stderr.take(), errors);
    read_all(child.stdout.take(), printed)?;
    (wait beside)?;
    return child.wait();
}

fun read_all(from: Option![io.PipeReader], into: *mut collections.ByteBuf) -> Result![(), io.IoError] {
    match move from {
        Option.None => {},
        Option.Some(given) => {
            var pipe = move given;
            var part: [16384]u8 = [0; 16384];
            for {
                const n = pipe.read(part[..])?;
                if n == 0 { break; }
                into.push_bytes(part[..n]);
            }
        },
    }
    return Result.Ok(());
}
