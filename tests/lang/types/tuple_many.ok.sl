// Each element adds types to the table while the tuple's own type is in use.
fun main() {
    const _a: ((i1, i2, i3), (i4, i5, i6), (i7, i8, i9), [3](i10, i11)) =
        ((0, 1, 2), (3, 4, 5), (6, 7, 8), [(9, 10); 3]);
    const _b: ((u1, u2, u3), (u4, u5, u6), (u7, u8, u9), [3](u10, u11)) =
        ((0, 1, 2), (3, 4, 5), (6, 7, 8), [(9, 10); 3]);
}
