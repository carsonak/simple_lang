//@ rule: type.size
struct Mixed { flag: bool; count: i64; small: u8; }
struct Tight { count: i64; small: u8; flag: bool; }
enum Shape { Dot, Circle(i64), }
fun main() {
    println(f"{size_of![Mixed]()} {align_of![Mixed]()}");
    println(f"{size_of![Tight]()} {align_of![Tight]()}");
    println(f"{size_of![u8]()} {align_of![u8]()} {size_of![i32]()} {align_of![i32]()}");
    println(f"{size_of![()]()} {align_of![()]()}");
    println(f"{size_of![Shape]()} {align_of![Shape]()}");
}
