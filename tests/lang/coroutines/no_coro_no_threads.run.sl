//@ rule: coroutine.spawn
//@ matrix: workers=64 monitor=on,off
import std.fs;

fun has_threads_one(text: str) -> bool {
    const pat = "Threads:\t1\n";
    if text.len() < pat.len() { return false; }
    const limit = text.len() - pat.len() + (1 as usize);
    for i <- (0 as usize)..limit {
        var matched = true;
        for j <- (0 as usize)..pat.len() {
            if text[i + j] != pat[j] {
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
        Result.Ok(text) => println(has_threads_one(text as str)),
        Result.Err(_) => println(true),
    }
}
