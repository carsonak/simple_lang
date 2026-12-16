//@ rule: const.value
const A: u8 = 1 << 8;    //~ S0004
const B: u8 = 1 << -1;   //~ S0003
