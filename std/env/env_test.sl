/// @file std/env/env_test.sl
/// @brief Tests of the program's arguments.
@[test]
fun args_lists_every_argument() {
    const all = args();
    assert(all.len() == args_count());
    for i <- 0..all.len() {
        assert(all[i] == arg(i).unwrap_or("missing"));
    }
}
