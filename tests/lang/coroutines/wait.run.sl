//@ rule: coroutine.wait
struct Job { task: Task![Result![i64, str]]; }
fun half(n: i64) -> Result![i64, str] {
    if n % 2 != 0 { return Result.Err("odd"); }
    return Result.Ok(n / 2);
}
fun quarter(n: i64) -> Result![i64, str] {
    const t = cor half(n);
    const job = Job.{ task: cor half(wait t?) };
    const q = wait job.task?;
    return Result.Ok(q);
}
fun main() { println(f"{quarter(12)} {quarter(6)}"); }
