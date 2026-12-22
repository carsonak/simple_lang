/// @file std/process/process_test.sl
/// @brief Tests of the running process and of the programs that it starts.

import std.io;
import std.time;

/// The kind of an error, in one word.
fun kind_of(e: *ProcessError) -> str {
    return match e.* {
        ProcessError.NotFound => "not found",
        ProcessError.Failed(_) => "failed",
        ProcessError.TimedOut(_) => "timed out",
        ProcessError.Io(_) => "io",
    };
}

/// Whether a program was ended by this signal.
fun ended_by(status: Status, wanted: i32) -> bool {
    return match status { Status.Killed(signal) => signal == wanted, Status.Exited(_) => false, };
}

@[test]
fun processor_time_grows_with_work() {
    const before = cpu_time();
    var x: u64 = 1;
    for i <- 0..20000000 {
        x = x.wrapping_mul(6364136223846793005).wrapping_add(i as u64);
    }
    const after = cpu_time();
    check(x != 0);
    check(after.total() > before.total());
    check(after.user >= before.user);
    check(after.system >= time.nanos(0));
}

@[test]
fun run_gives_what_was_printed() -> Result![(), ProcessError] {
    const out = run(["sh", "-c", "echo out; echo err >&2"])?;
    check(out.stdout_text()? == "out\n");
    check(out.stderr_text()? == "err\n");
    check(out.status.is_success());
    return Result.Ok(());
}

@[test]
fun arguments_are_passed_as_they_are() -> Result![(), ProcessError] {
    const out = run(["printf", "%s|", "a b", "\"'", "; echo no", "$HOME", "", "*"])?;
    check(out.stdout_text()? == "a b|\"'|; echo no|$HOME||*|");
    check(run(["echo", "a\0b"]).is_err());
    check(run([]).is_err());
    return Result.Ok(());
}

@[test]
fun a_program_runs_in_the_given_directory() -> Result![(), ProcessError] {
    check(run(["pwd"], dir: "/")?.stdout_text()? == "/\n");
    match run(["pwd"], dir: "/no/such/directory") {
        Result.Err(e) => check(kind_of(e.&) == "io"),
        Result.Ok(_) => check(false),
    }
    return Result.Ok(());
}

@[test]
fun failures_are_errors() {
    match run(["sh", "-c", "echo before; exit 3"]) {
        Result.Err(e) => { match move e {
            ProcessError.Failed(out) => {
                check(match out.status { Status.Exited(code) => code == 3, _ => false, });
                check(out.stdout.len() == 7);
            },
            _ => check(false),
        } },
        Result.Ok(_) => check(false),
    }
    match run(["sh", "-c", "kill -9 $$"]) {
        Result.Err(e) => { match move e {
            ProcessError.Failed(out) => { check(ended_by(out.status, 9)); },
            _ => check(false),
        } },
        Result.Ok(_) => check(false),
    }
    match run(["no-such-program-anywhere"]) {
        Result.Err(e) => check(kind_of(e.&) == "not found"),
        Result.Ok(_) => check(false),
    }
}

@[test]
fun much_output_on_both_streams_does_not_block() -> Result![(), ProcessError] {
    const out = run(["sh", "-c", "head -c 10000000 /dev/zero >&2; head -c 10000000 /dev/zero"])?;
    check(out.stdout.len() == 10000000);
    check(out.stderr.len() == 10000000);
    return Result.Ok(());
}

@[test]
fun a_time_limit_ends_the_program() {
    const start_time = time.Instant.now();
    match run(["sh", "-c", "echo begun; exec sleep 600"], timeout: time.seconds(1)) {
        Result.Err(e) => { match move e {
            ProcessError.TimedOut(out) => {
                check(out.stdout.len() == 6);
                check(not out.status.is_success());
            },
            _ => check(false),
        } },
        Result.Ok(_) => check(false),
    }
    // Also when it has closed its output, and when something it started has not.
    check(run(["sh", "-c", "exec >&- 2>&-; exec sleep 600"], timeout: time.millis(200)).is_err());
    check(run(["sh", "-c", "sleep 600 & exit 0"], timeout: time.millis(200)).is_err());
    check(start_time.elapsed() < time.seconds(300));
}

@[test]
fun programs_run_side_by_side() -> Result![(), ProcessError] {
    var first = start(["cat"], stdin: Stream.Pipe, stdout: Stream.Pipe)?;
    var second = start(["cat"], stdin: Stream.Pipe, stdout: Stream.Pipe)?;
    check(first.id() != second.id());
    check(ask(first.&mut, "one") == "one\n");
    check(ask(second.&mut, "two") == "two\n");
    check(ask(first.&mut, "again") == "again\n");
    check(first.wait().unwrap_or(Status.Killed(0)).is_success());
    check(first.wait().unwrap_or(Status.Killed(0)).is_success());
    check(second.wait().unwrap_or(Status.Killed(0)).is_success());
    return Result.Ok(());
}

/// Sends a line to `cat`, and reads it back with its line end.
fun ask(child: *mut Child, line: str) -> String {
    var answer = String();
    match child.stdin.take() {
        Option.Some(given) => {
            var to = move given;
            check(io.write_fully(to.&mut, f"{line}\n" as []u8).is_ok());
            child.stdin = Option.Some(move to);
        },
        Option.None => check(false),
    }
    match child.stdout.take() {
        Option.Some(given) => {
            var from = move given;
            var part: [16]u8 = [0; 16];
            for answer.len() <= line.len() {
                const n = from.read(part[..]).unwrap_or(0);
                if n == 0 { break; }
                answer.push_str(str.from_utf8(part[..n]).unwrap_or("?"));
            }
            child.stdout = Option.Some(move from);
        },
        Option.None => check(false),
    }
    return answer;
}

@[test]
fun a_child_can_be_asked_or_made_to_end() -> Result![(), ProcessError] {
    var asked = start(["sleep", "600"])?;
    check(asked.stop().is_ok());
    check(ended_by(asked.wait().unwrap_or(Status.Exited(0)), 15));
    var killed = start(["sleep", "600"])?;
    check(killed.kill().is_ok());
    check(ended_by(killed.wait().unwrap_or(Status.Exited(0)), 9));
    // It is gone, and its number may belong to somebody else.
    check(killed.kill().is_ok() and killed.stop().is_ok());
    return Result.Ok(());
}

/// Whether the system still has a process of this number.
fun exists(number: i64) -> bool { return run(["sh", "-c", f"kill -0 {number}" as str]).is_ok(); }

@[test]
fun a_child_ends_with_its_owner() -> Result![(), ProcessError] {
    const number = :scope {
        const child = start(["sleep", "600"])?;
        check(exists(child.id()));
        yield :scope child.id();
    };
    check(not exists(number));
    return Result.Ok(());
}

@[test]
fun a_detached_child_goes_on() -> Result![(), ProcessError] {
    const child = start(["sleep", "600"])?;
    const number = child.id();
    (move child).detach();
    check(exists(number));
    check(run(["sh", "-c", f"kill {number}" as str]).is_ok());
    return Result.Ok(());
}

@[test]
fun a_program_gets_no_other_open_file() -> Result![(), ProcessError] {
    const other = start(["cat"], stdin: Stream.Pipe, stdout: Stream.Pipe)?;
    // The 3 is the directory that ls reads.
    check(run(["ls", "/proc/self/fd"])?.stdout_text()? == "0\n1\n2\n3\n");
    check(other.id() > 0);
    return Result.Ok(());
}

@[test]
fun requests_to_stop_are_received() -> Result![(), ProcessError] {
    const requests = match stop_requests() {
        Result.Ok(requests) => move requests,
        Result.Err(e) => { return Result.Err(ProcessError.Io(e)); },
    };
    _ = run(["sh", "-c", f"kill -TERM {id()}" as str])?;
    check(match <-requests { StopRequest.Terminate => true, _ => false, });
    _ = run(["sh", "-c", f"kill -INT {id()}" as str])?;
    check(match <-requests { StopRequest.Interrupt => true, _ => false, });
    check(stop_requests().is_err());
    return Result.Ok(());
}

/// A program that runs until it is asked to stop. Its shell gets the usual reaction to
/// signals, whatever this program does with them.
@[test]
fun a_child_does_not_inherit_how_signals_are_handled() -> Result![(), ProcessError] {
    _ = stop_requests();
    var child = start(["sleep", "600"])?;
    check(child.stop().is_ok());
    check(ended_by(child.wait().unwrap_or(Status.Exited(0)), 15));
    return Result.Ok(());
}
