//@ rule: coroutine.wait
struct Job { task: Option![Task![i64]]; }
fun work() -> i64 { return 1; }
fun f() -> i64 {
    var job = Job.{ task: Option.Some(cor work()) };
    return match job.task.take() {
        Option.Some(t) => wait t,
        Option.None => 0,
    };
}
