//@ rule: type.text_number
fun main() {
    _ = "12".to_i64(10);   //~ S0016
    _ = "12".to_u64(1, 2); //~ S0016
}
