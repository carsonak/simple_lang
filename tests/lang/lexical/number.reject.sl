//@ rule: lex.number
const A = 0b102;  //~ L0002
const B = 0o8;    //~ L0002
const C = 0x;     //~ L0002
const D = 1__000; //~ L0002
const E = 1_;     //~ L0002
fun main() {}
