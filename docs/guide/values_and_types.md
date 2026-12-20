# Values and types

## Names for values

```slang run
fun main() {
    const limit = 3;     // never changes
    var count = 0;       // can change
    count += limit;
    println(f"{count}");
}
```

```text output
3
```

`const` is the usual choice. A `const` cannot be changed at all, also not its fields or elements:

```slang reject=S0005
fun main() {
    const count = 0;
    count += 1;
}
```

The compiler knows the type from the value. It can also be written: `const limit: u8 = 3;`. Types never convert silently, so a value has to have the type that is written.

A name may use the letters of any language: `const größe = 2;` and `const 计数器 = 0;` are fine. The compiler warns about a name that mixes Cyrillic letters with Latin ones, since `pаy` with a Cyrillic `а` looks just like `pay`.

`var x: T;` without a value starts as zero: `0`, `false`, empty text, and for a struct the zero value of each field. A few types have no zero value, such as pointers; leaving the value out is then an error.

## Integers

`i64` is a whole number with a sign in 64 bits, and the type of `3` when nothing says otherwise. `u8` has no sign and 8 bits. Any width from 1 to 512 bits works: `i24`, `u12`, `u256`, `u512`. `usize` is as wide as an address; lengths and positions have this type.

```slang run
fun main() {
    const flags = 0b1010_0001;   // binary
    const color = 0xFF_80_00;    // hexadecimal
    const large = 1_000_000;
    println(f"{flags} {color} {large}");
    println(f"{7 / 2} {7 % 2} {2 ** 10}");
}
```

```text output
161 16744448 1000000
3 1 1024
```

A result that does not fit its type is a mistake. `slangc run`, `slangc test`, and builds without `-O` stop the program when it happens:

```slang trap=RT0016
fun main() {
    var small: u8 = 250;
    for _ <- 0..10 { small += 1; }
    println(f"{small}");
}
```

Where it is not a mistake, a method says what is meant. It does the same in every build:

```slang run
fun main() {
    const a: u8 = 250;
    println(f"{a.wrapping_add(10)}");
    match a.checked_add(10) {
        Some(sum) => { println(f"{sum}"); }
        None => { println("does not fit"); }
    }
}
```

```text output
4
does not fit
```

`bigint` has no limit at all:

```slang run
fun main() {
    const x: bigint = 2;
    println(f"{x ** 100}");
}
```

```text output
1267650600228229401496703205376
```

## Other numbers

`f64` and `f32` are floating-point numbers: `3.14`, `1e-9`. `bigrat` holds exact fractions, and `bigfloat` floats of any precision.

`as` converts. It never fails, but may lose something: a float loses its fraction, and a narrower integer the high bits. `checked_as` notices that, and gives an [`Option`](errors.md):

```slang run
fun main() {
    const pi = 3.99;
    const n = 300;
    println(f"{pi as i64} {n as u8} {n as f64}");
    println(f"{n.checked_as![u8]().unwrap_or(255)}");
}
```

```text output
3 44 300
255
```

Both sides of an operator have the same type. `n + pi` is an error; write `n as f64 + pi`.

## Text

| Type | Is |
| --- | --- |
| `str` | text that something else owns, such as `"abc"` in the program itself |
| `String` | text that owns its memory and can grow |
| `char` | one Unicode character: `'a'`, `'\u{1F600}'` |

Both kinds of text are always valid UTF-8.

```slang run
fun main() {
    var line = String("one");
    line.push_str(", two");
    const n = 42;
    println(f"{line}: {line.len()} bytes");
    println(f"{n:x} {3.14159:.2f} {{braces}}");
}
```

```text output
one, two: 8 bytes
2a 3.14 {braces}
```

After a colon stands how a value is shown: `x` for hexadecimal, `.2f` for two digits after the point.

## Several values together

A tuple groups a few values of any type:

```slang run
fun divide(a: i64, b: i64) -> (i64, i64) {
    return (a / b, a % b);
}

fun main() {
    const (quotient, rest) = divide(17, 5);
    const pair = divide(9, 2);
    println(f"{quotient} {rest} {pair.0}");
}
```

```text output
3 2 4
```

## Text, bytes, and characters

`str` and `String` hold UTF-8, where a character takes one to four bytes. Lengths and positions count bytes, so that they cost nothing to find. A loop gives characters, and with two names also where each one starts:

```slang run
fun main() {
    const name = "Zoë";
    println(f"{name.len()} bytes, the first is {name[0]}");
    for i, c <- name {
        println(f"{i}: {c}");
    }
    println(name[..2]);
}
```

```text output
4 bytes, the first is 90
0: Z
1: o
2: ë
Zo
```

Cutting a character in two stops the program ([RT0020](../errors/RT0020.md)). Bytes from outside become a text with `str.from_utf8(bytes)`, which answers with an error when they are none.

## Arrays and slices

An array has a fixed length, which is part of its type: `[3]i64`. A slice, `[]i64`, is a view of some elements of an array, whatever its length. `days[..]` is a view of all of them:

```slang run
fun sum(numbers: []i64) -> i64 {
    var total = 0;
    for n <- numbers { total += n; }
    return total;
}

fun main() {
    const days: [3]i64 = [31, 28, 31];
    const zeros = [0; 100];
    println(f"{days[1]} {days.len()} {zeros.len()}");
    println(f"{sum(days[..])} {sum(days[1..3])}");
}
```

```text output
28 3 100
90 59
```

Positions count from 0, and `1..3` stands for 1 and 2. A position outside of the array stops the program. For a list that grows there is `Vec` in [`std.collections`](../stdlib_design.md).
