/// @file std/c/c.sl
/// @brief The integer types of C, for the declarations of C functions.
///
/// C does not fix the width of `int` or `long`: a `long` has 64 bits on 64-bit Linux, but 32 on
/// 32-bit systems and on Windows. These names stand for the type of the system that the program is
/// compiled for (`--target`):
///
/// ```slang
/// import std.c;
///
/// extern "C" fun labs(number: c.Long) -> c.Long;
///
/// @[unsafe]
/// fun main() { println(labs(-7)); }
/// ```
///
/// They are other names for types such as `i64`, and not types of their own. A program that gives an
/// `i64` to a `c.Long` compiles only where both are the same; use `as`, and `slangc check --target`
/// for the other systems. `size_t` is `usize`, and `float` and `double` are `f32` and `f64`.

/// `char`: 8 bits, with a sign on x86 and without one on Linux for ARM, RISC-V, POWER and Z.
pub type Char = __c_char;

/// `short`.
pub type Short = i16;

/// `unsigned short`.
pub type UShort = u16;

/// `int`: 32 bits on every system that `slangc` compiles for today.
pub type Int = __c_int;

/// `unsigned int`.
pub type UInt = __c_uint;

/// `long`: 64 bits on 64-bit Linux, 32 on 32-bit systems and on Windows.
pub type Long = __c_long;

/// `unsigned long`.
pub type ULong = __c_ulong;

/// `long long`.
pub type LongLong = i64;

/// `unsigned long long`.
pub type ULongLong = u64;
