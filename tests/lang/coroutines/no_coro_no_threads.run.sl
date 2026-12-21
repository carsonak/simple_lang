//@ rule: coroutine.no_threads
import std.fs;
import std.strings;

fun main() {
    const status = fs.read_to_string("/proc/self/status");
    match status {
        Result.Ok(text) => {
            var threads_one = false;
            for line <- strings.split(text, "\n") {
                if strings.starts_with(line, "Threads:") and strings.ends_with(strings.trim(line), "1") {
                    threads_one = true;
                }
            }
            println(threads_one);
        }
        Result.Err(_) => {
            // Non-procfs environment: skip cleanly.
            println(true);
        }
    }
}
