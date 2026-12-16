//@ rule: lex.separator
const A = 1__000; //~ L0002
const B = 1_000_; //~ L0002
const C = 0x_FF;  //~ L0002
