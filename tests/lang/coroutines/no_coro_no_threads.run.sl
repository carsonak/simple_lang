//@ rule: coroutine.no_threads
import std.fs;

fun has_threads_one(bytes: []u8) -> bool {
    const pat = "Threads:\t1\n".as_bytes();
    if bytes.len() < pat.len() { return false; }
    for i <- 0..(bytes.len() - pat.len() + 1) {
        var matched = true;
        for j <- 0..pat.len() {
            if bytes[i + j] != pat[j] {
                matched = false;
                break;
            }
        }
        if matched { return true; }
    }
    return false;
}

fun main() {
    const status = fs.read_text("/proc/self/status");
    match status {
        Result.Ok(text) => println(has_threads_one((text as str).as_bytes())),
        Result.Err(_) => println(true),
    }
}
