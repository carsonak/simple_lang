//@ rule: coroutine.wait
//@ matrix: workers=1,2,4,64 monitor=on,off
//@ matrix: workers=1 seed=1,2,3
struct Job { task: Option![Task![Result![i64, str]]]; }
fun half(n: i64) -> Result![i64, str] {
    if n % 2 != 0 { return Result.Err("odd"); }
    return Result.Ok(n / 2);
}
fun quarter(n: i64) -> Result![i64, str] {
    const t = cor half(n);
    var job = Job.{ task: Option.Some(cor half(wait t?)) };
    const res = match job.task.take() {
        Option.Some(u) => wait u,
        Option.None => Result.Err("none"),
    };
    return match res {
        Result.Ok(v) => Result.Ok(v),
        Result.Err(_) => Result.Err("odd"),
    };
}
fun main() { println(f"{quarter(12)} {quarter(6)}"); }
