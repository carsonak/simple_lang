/// @file std/process/process_test.sl
/// @brief Tests of the processor time of the process.

import std.time;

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
