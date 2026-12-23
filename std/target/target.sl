/// @file std/target/target.sl
/// @brief What a program may know about the system that it is compiled for (`--target`,
///        `--target-cpu`), while it is compiled.

/// Width of an address, and so of `usize` and `isize`: 64, or 32 on small systems.
pub const POINTER_BITS: usize = __target_value("pointer_bits");

/// Bytes of the widest vector that is worth using: 16 on every x86-64 and 64-bit ARM, more with a
/// `--target-cpu` that has more, and also 16 where the processor has no vectors. A `Simd` of this
/// size is not taken apart and wastes nothing:
///
/// ```slang
/// import std.target;
///
/// const LANES: usize = target.VECTOR_BYTES / 4;
///
/// fun sum(values: []f32) -> f32 {
///     var lanes = Simd![f32, LANES]();
///     var at: usize = 0;
///     for at + LANES <= values.len() {
///         lanes += Simd![f32, LANES].load(values, at);
///         at += LANES;
///     }
///     var total = lanes.reduce_add();
///     for value <- values[at..] { total += value; }
///     return total;
/// }
///
/// fun main() { println(sum([1.0, 2.0, 3.0, 4.0, 5.0])); }
/// ```
pub const VECTOR_BYTES: usize = __target_value("vector_bytes");

/// Bytes that two processor cores pass between them at once. Values that different coroutines
/// change often are best kept that far apart.
pub const CACHE_LINE_BYTES: usize = __target_value("cache_line_bytes");

/// Whether the lowest byte of a number comes first in memory, as on nearly all systems.
pub const IS_LITTLE_ENDIAN: bool = __target_value("is_little_endian") == 1;
