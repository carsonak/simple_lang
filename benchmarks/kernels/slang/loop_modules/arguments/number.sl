/// The number that `text` spells.
fun number(text: str) -> i64 {
    var n = 0;
    for digit <- text as []u8 { n = n * 10 + (digit - 48) as i64; }
    return n;
}
