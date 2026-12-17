fun text(s: String) -> String { return s; }
@[test]
fun goes_on() {
    var s = String("a");
    check(s.len() == 1, msg: text(move s).as_str());
    s = String("b");
    check(s.len() == 1);
    check(s.len() == 1, msg: "a text");
}
