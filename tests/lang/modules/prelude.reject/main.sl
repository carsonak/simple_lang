//@ rule: module.prelude
// Only these three names come without an import.
import a;
enum Option { Yes, No, }
fun main() {
    const mine: Option = a.one(); //~ S0010
    const cell = Cell(1); //~ S0006
}
