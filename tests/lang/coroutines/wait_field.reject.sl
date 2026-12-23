//@ rule: coroutine.wait
struct Job { task: Task![i64]; }
fun work() -> i64 { return 1; }
fun f() -> i64 {
    const job = Job.{ task: cor work() };
    return wait job.task; //~ S0024
}
