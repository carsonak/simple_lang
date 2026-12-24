//@ rule: target.feature
//@ processor: x86_64
@[target_feature("aes,pclmul")]
fun aes_fn() -> i64 { return 1; }

@[target_feature("not_a_real_feature")] //~ S0052
fun bad_attr() {}

fun safe_caller() -> i64 {
    _ = target_has("not_a_real_feature"); //~ S0013
    _ = cpu_has("not_a_real_feature");    //~ S0013
    return aes_fn();                      //~ S0038
}
