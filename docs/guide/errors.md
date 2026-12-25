# Missing values and errors

The lost property office of a zoo hears two kinds of questions. "Has anybody found a blue umbrella?" may be answered with an umbrella, or with a friendly no. That no is not a failure, it is one of the two answers. "Please send my umbrella to this address" can go wrong in several ways, and then the visitor wants to know why.

A function has the same two kinds of answers. Many languages use *null* for "nothing there" and *exceptions* for "something went wrong", and both are easy to forget until a program crashes. simple_lang has neither. A function that may have nothing to give returns an `Option`, one that may fail returns a `Result`, and the compiler makes sure that somebody looks.

## At a glance

- An `Option![T]` is `Some(value)` or `None`.
- A `Result![T, E]` is `Ok(value)` or `Err(error)`, and the error says why.
- `?` takes the value out, or returns the failure to the caller at once.
- A `Result` that nobody looks at is an error ([`S0037`](../errors/S0037.md)).
- `assert` and `panic` are for mistakes in the program itself. They stop it.

## Maybe nothing: `Option`

```slang run
fun find(shelf: []str, wanted: str) -> Option![usize] {
    for i, thing <- shelf {
        if thing == wanted { return Option.Some(i); } // found, and here it is
    }
    return Option.None; // looked everywhere
}

fun main() {
    const shelf = ["glove", "umbrella", "teddy"];
    match find(shelf[..], "umbrella") {
        Some(place) => { println(f"on shelf {place}"); }
        None => { println("sorry, not here"); }
    }
    println(find(shelf[..], "hat").is_none());
}
```

```text output
on shelf 1
true
```

`Option![usize]` in the first line tells every caller that there may be no answer. It is an [enum](structs_and_enums.md#one-of-several-enum) with the variants `Some` and `None`, so a `match` takes it apart and has to handle both.

An `Option![usize]` is not a `usize`. You cannot compute with it by accident, which is the whole point:

```slang reject=S0010
fun find() -> Option![i64] { return Option.Some(3); }

fun main() {
    const place: i64 = find(); // S0010: there may be no place
    println(f"{place}");
}
```

### Shorter than a `match`

Often only one of the two cases is interesting, or there is an obvious replacement. For that, there are shorter ways:

```slang run
fun find(shelf: []str, wanted: str) -> Option![usize] {
    for i, thing <- shelf {
        if thing == wanted { return Option.Some(i); }
    }
    return Option.None;
}

fun main() {
    const shelf = ["glove", "umbrella", "teddy"];

    if const Some(place) = find(shelf[..], "teddy") { // only if there is one
        println(f"on shelf {place}");
    } else {
        println("sorry");
    }

    const door = find(shelf[..], "hat").map(fun(place: usize) -> usize { return place + 100; });
    println(door.unwrap_or(0)); // 0 stands for the front desk
}
```

```text output
on shelf 2
0
```

To change what is inside, look at it through a pointer: write `.&mut` after the value. The name then points to the part, as a `*mut` parameter does:

```slang run
fun main() {
    var found: Option![String] = Option.Some(String("teddy"));
    if const Option.Some(thing) = found.&mut { // `thing` is a `*mut String`
        thing.push_str(" with one ear");
    }
    println((move found).unwrap_or(String("nothing")));

    var count: Option![i64] = Option.Some(3);
    if var Option.Some(n) = count { n += 1; println(n); } // `if var` changes a copy
    println(count.unwrap_or(0));
}
```

```text output
teddy with one ear
4
3
```

| Method | Gives |
| --- | --- |
| `unwrap_or(x)` | the value, or `x` if there is none |
| `map(f)` | `Some(f(value))`, or `None` as before |
| `and_then(f)` | the same, for an `f` that gives an `Option` itself |
| `ok_or(error)` | a `Result`: `Ok(value)`, or `Err(error)` for `None` |
| `is_some()`, `is_none()` | a `bool` |
| `take()` | the value, and leaves `None` in its place |

## A value or an error: `Result`

Each thing in the office has a label with a number on it. Reading the number can fail, and there is more than one reason. An enum is good at listing reasons:

```slang run
enum LabelError {
    Empty,
    NotDigit(u8), // the byte that is not one
}

fun read_label(text: str) -> Result![i64, LabelError] {
    if text.len() == 0 { return Result.Err(LabelError.Empty); }
    var number = 0;
    for byte <- text as []u8 {
        if byte < 48 or byte > 57 { return Result.Err(LabelError.NotDigit(byte)); } // '0' is 48
        number = number * 10 + (byte - 48) as i64;
    }
    return Result.Ok(number);
}

fun show(text: str) {
    match read_label(text) {
        Ok(number) => { println(f"thing number {number}"); }
        Err(why) => {
            match why {
                Empty => { println("the label is empty"); }
                NotDigit(byte) => { println(f"'{byte as char}' is not a digit"); }
            }
        }
    }
}

fun main() {
    show("42");
    show("4x");
    show("");
}
```

```text output
thing number 42
'x' is not a digit
the label is empty
```

`Result![i64, LabelError]` names both types: that of the value, and that of the error. Whoever calls `read_label` sees in its first line what can go wrong, and the `match` on the error handles each reason. (For real numbers there is `i64.from_str(text)`, which returns a `Result` too.)

### Passing an error on: `?`

A function that needs two labels does not know what to do about a bad one. Its caller does. So it hands the error on, and `?` is the short way to say that:

```slang run
import std.core;

fun read_label(text: str) -> Result![i64, str] {
    if text.len() == 0 { return Result.Err("the label is empty"); }
    return i64.from_str(text).map_err(fun(_: core.ParseError) -> str { return "not a number"; });
}

/// How many things came between two labels.
fun between(first: str, last: str) -> Result![i64, str] {
    const from = read_label(first)?; // the number, or leave with the error
    const to = read_label(last)?;
    return Result.Ok(to - from);
}

fun main() {
    println(f"{between("10", "42").unwrap_or(0)}");
    match between("10", "") {
        Ok(count) => { println(count); }
        Err(why) => { println(f"cannot tell: {why}"); }
    }
}
```

```text output
32
cannot tell: the label is empty
```

![With Ok(10), the value 10 goes on to the next line of between. With an Err, between returns the same error to its caller at once.](../images/question_mark.svg)

`read_label(first)?` is the number itself if there is one. If not, `between` ends right there and returns the error, and its remaining lines do not run. The same works for an `Option`: `?` takes the value, or returns `None`.

The function must be able to return that error, so both error types have to be the same ([`S0018`](../errors/S0018.md)). When they differ, `map_err` turns one into the other first, as `read_label` does above with the error of `from_str`.

### An error cannot be overlooked: `S0037`

What happens if nobody looks at a `Result`? In simple_lang, the program does not compile:

```slang reject=S0037
fun send(address: str) -> Result![(), str] {
    if address.len() == 0 { return Result.Err("no address"); }
    return Result.Ok(());
}

fun main() {
    send(""); // S0037: did it work?
}
```

`()` is the type of "no value", since there is nothing to say when sending worked. You have three answers to this message. Handle the error with a `match`, pass it on with `?`, or write `_ = send("");` to say that it does not matter this time.

### Errors in `main`

`main` may return a `Result` as well. An error that arrives there is printed, and the program ends with status 1, which tells the system that it failed:

```slang exit=1
import std.env;

fun main() -> Result![(), str] {
    const address = env.arg(1).ok_or("usage: send <address>")?;
    println(f"sending to {address}");
    return Result.Ok(());
}
```

```text
error: usage: send <address>
```

> [!TIP]
> Start with `str` as the type of your errors. It is enough for a message to a person. Make it an enum when the caller should do something different for each reason, because then a `match` can tell them apart.

## Stopping the program: `assert` and `panic`

"No umbrella today" can happen in the best of offices. A shelf with a negative number cannot, and if there is one, somebody made a mistake in the program. Going on would only hide it. `assert` states what has to be true, and stops the program if it is not:

```slang trap=RT0015
fun average(prices: []f64) -> f64 {
    assert(prices.len() > 0, msg: "nothing to average"); // RT0015
    var sum = 0.0;
    for price <- prices { sum += price; }
    return sum / prices.len() as f64;
}

fun main() { println(f"{average([])}"); }
```

It shows the condition, the two values that it compared, and your message:

```text
panic[RT0015]: assertion failed: prices.len() > 0
  left:  0
  right: 0
  nothing to average
  at office.sl:2:5
  at average (office.sl:2)
  at main (office.sl:8)
```

`panic("message")` stops in any case. Use it for a place that the program should never get to.

The language stops a program in the same way when going on would be wrong, for example at an index outside of an array ([`RT0010`](../errors/RT0010.md)), at a division by zero ([`RT0001`](../errors/RT0001.md)), or at a number that does [not fit its type](values_and_types.md#when-a-result-does-not-fit-rt0016). Each of these messages has a code that starts with `RT`, and `slangc explain RT0010` explains it.

> [!WARNING]
> A program that stops this way ends at once. It runs no destructors, and nothing can catch it. So never use `panic` for something that can happen in a correct program, such as a missing file or a typing mistake of the user. That is what `Result` is for.

### Where it happened: the trace

Below the message stand the calls that led there, the most recent one first. In the example, `main` called `average` in line 8, and `average` stopped in line 2. `--trace` chooses how much of this is shown:

- `--trace=lines` shows the functions with their files and lines. This is usual for `slangc run`, `slangc test` and builds without `-O`.
- `--trace=names` shows only the names, so that the program does not have to contain tables of lines. This is usual for optimised builds.
- `--trace=none` shows no calls, and leaves the names and most of the data about calls out of the program, which makes it smaller.

A project can also set this for all its builds, see [profiles](modules.md#profiles-and-build-settings).

Code written in C appears with its address and `(no name)`. In an optimised build, the compiler may merge a small function into its caller, and then it does not appear on its own. If a [coroutine](coroutines.md) stops the program, the last line shows the call that started it.

## What to use

| What can happen | Use |
| --- | --- |
| there may be no answer, and that is fine | `Option![T]` |
| it can fail, and the caller should know why | `Result![T, E]` |
| the caller of my function should deal with it | `?` |
| there is a good replacement | `unwrap_or(x)` |
| it can only happen if the program is wrong | `assert(condition, msg: "...")` |

## Going on

- Lists and tables, which answer many questions with an `Option`: [Collections](collections.md).
- Testing that a function fails when it should: [Tests](modules.md#tests).
- The exact rules: [Every exit has a value](../reference/control_flow_and_ownership.md#every-exit-has-a-value).
