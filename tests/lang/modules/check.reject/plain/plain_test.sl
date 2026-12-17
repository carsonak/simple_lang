fun text(s: String) -> String { return s; }
@[test]
fun the_program_goes_on() {
    var s = String("a");
    check(s.len() == 1, msg: text(move s).as_str());
    println(s.as_str()); //~ S0012
}
@[test]
fun arguments() {
    check(1); //~ S0010
    check(true, "a"); //~ S0016
    check(); //~ S0016
}
