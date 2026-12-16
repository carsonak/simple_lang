//@ rule: coroutine.wait
import std.core;
struct Job { task: Task![core.Result![i64, str]]; }
fun half(n: i64) -> core.Result![i64, str] {
    if n % 2 != 0 { return core.Result.Err("odd"); }
    return core.Result.Ok(n / 2);
}
fun quarter(n: i64) -> core.Result![i64, str] {
    const t = cor half(n);
    const job = Job.{ task: cor half(wait t?) };
    const q = wait job.task?;
    return core.Result.Ok(q);
}
fun main() { println(f"{quarter(12)} {quarter(6)}"); }
