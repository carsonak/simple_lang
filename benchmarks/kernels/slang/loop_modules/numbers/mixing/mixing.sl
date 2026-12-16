/// One step, which needs the result of the one before.
pub fun step(acc: u64, i: u64) -> u64 {
    return (acc ^ (acc >> 13)).wrapping_mul(0xBF58_476D_1CE4_E5B9).wrapping_add(i);
}
