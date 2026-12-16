//@ rule: lex.escape
const A = "\q";          //~ L0003
const B = "\x4";         //~ L0003
const C = "\ux";         //~ L0003
const D = "\u{110000}";  //~ L0003
const E = "\u{D800}";    //~ L0003
const F = "\u{41";       //~ L0003
fun main() {}
