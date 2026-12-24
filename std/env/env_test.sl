/// @file std/env/env_test.sl
/// @brief Tests of the program's arguments and environment.
@[test]
fun args_lists_every_argument() {
    const all = args();
    assert(all.len() == args_count());
    for i <- 0..all.len() {
        assert(all[i] == arg(i).unwrap_or("missing"));
    }
}

@[test]
fun a_name_with_a_zero_byte_is_no_variable() {
    assert(get("PATH").is_some());
    assert(get("PATH\0BAR").is_none());
}
