# Missing values and errors

There are no exceptions and no null. A function that may have nothing to give, or may fail, says so in its type.

## `Option`: maybe nothing

```slang run
fun find(numbers: []i64, wanted: i64) -> Option![usize] {
    for i, n <- numbers {
        if n == wanted { return Option.Some(i); }
    }
    return Option.None;
}

fun main() {
    const primes = [2, 3, 5, 7];
    match find(primes[..], 5) {
        Some(index) => { println(f"at {index}"); }
        None => { println("not there"); }
    }
    println(f"{find(primes[..], 6).unwrap_or(99)}");
}
```

```text output
at 2
99
```

An `Option![usize]` is not a `usize`. The program cannot forget that there may be none:

```slang reject=S0010
fun find() -> Option![i64] { return Option.Some(3); }

fun main() {
    const n: i64 = find();
    println(f"{n}");
}
```

| Method | Gives |
| --- | --- |
| `unwrap_or(x)` | the value, or `x` |
| `map(f)` | `f` of the value, if there is one |
| `and_then(f)` | the same when `f` itself gives an `Option` |
| `ok_or(error)` | a `Result` |
| `is_some()`, `is_none()` | a `bool` |
| `take()` | the value, and leaves `None` in its place |

## `Result`: a value or an error

```slang run
enum ParseError {
    Empty,
    NotDigit(u8),
}

fun parse(text: str) -> Result![i64, ParseError] {
    if text.len() == 0 { return Result.Err(ParseError.Empty); }
    var n = 0;
    for byte <- text as []u8 {
        if byte < 48 or byte > 57 { return Result.Err(ParseError.NotDigit(byte)); }
        n = n * 10 + (byte - 48) as i64;
    }
    return Result.Ok(n);
}

fun add(a: str, b: str) -> Result![i64, ParseError] {
    return Result.Ok(parse(a)? + parse(b)?);
}

fun show(result: Result![i64, ParseError]) {
    match result {
        Ok(sum) => { println(f"{sum}"); }
        Err(error) => {
            const why = match error {
                Empty => "nothing there",
                NotDigit(_) => "not a number",
            };
            println(why);
        }
    }
}

fun main() {
    show(add("40", "2"));
    show(add("40", "x"));
}
```

```text output
42
not a number
```

`?` takes the value out of an `Ok`. If it is an `Err`, the function returns that error at once. The error types have to be the same; `map_err` converts one into another.

An error cannot be overlooked. A value that nothing uses is rejected, and a `Result` is one:

```slang reject=S0037
fun save() -> Result![(), str] { return Result.Err("disk full"); }

fun main() { save(); }
```

Handle it, pass it on with `?`, or write `_ = save();` to say that it does not matter.

`main` may return a `Result` too. An `Err` is then printed, and the program ends with status 1.

## Stopping the program

An error that can happen in a correct program belongs in a `Result`. For a mistake in the program itself there are two functions that stop it:

```slang trap=RT0015
fun average(numbers: []f64) -> f64 {
    assert(numbers.len() > 0);
    var sum = 0.0;
    for n <- numbers { sum += n; }
    return sum / numbers.len() as f64;
}

fun main() { println(f"{average([])}"); }
```

`assert` stops when its condition is false, and shows the values it compared. `panic("message")` always stops.

The language stops a program in the same way when going on would be wrong:

```slang trap=RT0010
fun main() {
    const days = [31, 28, 31];
    var month = 0;
    for _ <- 0..12 { month += 1; }
    println(f"{days[month]}");
}
```

The message has a code like any other error, here `RT0010`, and `slangc explain RT0010` explains it.

After the message come the calls that led there, the most recent first:

```text
panic[RT0010]: index out of bounds
  at main.sl:5:16
  at month_length (main.sl:5)
  at main (main.sl:9)
```

How much a trap shows is chosen with `--trace`:

- `--trace=lines`, the default for `slangc run`, `slangc test` and `-O0`, shows each function with the file and line of the call.
- `--trace=names`, the default of optimised builds, shows only the names, so that the executable carries no line tables.
- `--trace=none` shows no calls and leaves the names out of the executable.

Each frame shows what is known of it: code written in C shows its address and `(no name)`. In an optimised build, a function that the compiler merged into its caller has no frame of its own. A trap in a coroutine ends with the call that started the coroutine.
