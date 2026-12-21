//@ rule: simd.type
fun bad_types(
    a: Simd![u32, 3],     //~ S0008
    b: Simd![u32, 0],     //~ S0008
    c: Simd![u32, 128],   //~ S0008
    d: Simd![String, 4],  //~ S0008
    e: Simd![u32],        //~ S0009
) {}
