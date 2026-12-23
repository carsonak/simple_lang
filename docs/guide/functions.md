# Functions

```slang run
/// The larger of two numbers.
fun larger(a: i64, b: i64) -> i64 {
    if a > b { return a; }
    return b;
}

fun main() {
    println(f"{larger(3, 8)}");
}
```

```text output
8
```

Each parameter has a type, and `->` gives the type of the result. Without `->`, a function returns nothing. The order of functions in a file does not matter.

A declared result is a promise. A path that ends without one is an error, also when you know that it is never taken:

```slang reject=S0032
fun sign(x: i64) -> i64 {
    if x > 0 { return 1; }
    if x <= 0 { return -1; }
}
```

The compiler does not compare the two conditions. Leave the second one out:

```slang
fun sign(x: i64) -> i64 {
    if x > 0 { return 1; }
    return -1;
}
```

## Arguments by name

A parameter may have a default. A call leaves it out, or gives it by its name:

```slang run
fun greet(name: str, greeting: str = "Hello", times: i64 = 1) {
    for _ <- 0..times { println(f"{greeting}, {name}!"); }
}

fun main() {
    greet("Ada");
    greet("Grace", times: 2);
    greet("Alan", greeting: "Good night");
}
```

```text output
Hello, Ada!
Hello, Grace!
Hello, Grace!
Good night, Alan!
```

`greet("Ada", "Hi")` is an error, because a reader could not tell which parameter `"Hi"` is for. The same holds for a type that is called to make a value: `Vec![i64](cap: 100)`, not `Vec![i64](100)`. Parameters without a default can be named too, as in `greet(name: "Ada")`.

A default may read the parameters before it, as long as its value owns what it holds:

```slang run
fun part(text: str, from: usize = 0, to: usize = text.len()) -> str {
    return text[from..to];
}

fun main() {
    println(part("good night"));
    println(part("good night", from: 5));
}
```

```text output
good night
night
```

## Any number of values

A function that works on any number of values takes a slice, `[]T`. A call gives it a list, or a slice such as `prices[..]`, all elements of an array or a `Vec`. Neither is copied:

```slang run
fun total(numbers: []i64) -> i64 {
    var sum = 0;
    for n <- numbers { sum += n; }
    return sum;
}

fun main() {
    println(f"{total([])} {total([1, 2, 3])}");
    const prices = [10, 20];
    println(f"{total(prices[..])}");
}
```

```text output
0 6
30
```

## Changing something of the caller

Parameters cannot be changed. A function that should change a variable of the caller takes a pointer to it, `*mut T`, and the caller shows that with `.&mut`:

```slang run
fun double(x: *mut i64) {
    x.* *= 2;
}

fun main() {
    var n = 21;
    double(n.&mut);
    println(f"{n}");
}
```

```text output
42
```

`p.*` is what `p` points to. A `*T`, made with `.&`, can only be read through. Pointers are also called references, and the chapter on [ownership](ownership.md#lending-a-value-t-t-and-str) says how long one may be used. A reader of `double(n.&mut)` sees that `n` may change, without looking up `double`.

## For every type

What stands in `![...]` is filled in with types when the function is used:

```slang run
fun swap![A, B](pair: (A, B)) -> (B, A) {
    return (pair.1, pair.0);
}

fun largest![T: Ord](items: []T) -> Option![T] {
    if items.len() == 0 { return Option.None; }
    var best = items[0];
    for item <- items {
        if item > best { best = item; }
    }
    return Option.Some(best);
}

fun main() {
    println(f"{swap((1, true))}");
    println(f"{largest([3, 9, 4]).unwrap_or(0)}");
}
```

```text output
(true, 1)
9
```

The types are known from the arguments here. Where they are not, write them: `largest![i64]([])`.

`T: Ord` is a bound: `T` may be any type whose values have an order. A function is checked once, where it is written, and can only use what its bounds promise:

```slang reject=S0028
fun larger![T](a: T, b: T) -> T {
    return if a > b { yield a; } else { yield b; };
}
```

| Bound | Allows |
| --- | --- |
| `Numeric` | `+ - * /` |
| `Ord` | `<=>`, `<`, `<=`, `>`, `>=` |
| `Eq` | `==`, `!=` |
| `Hash` | a key of a hash map |
| `Copy` | using a value more than once without `move` |
| `Word` | being the value of a `sync.Atomic`, which coroutines change at the same time |

`T: Ord + Hash` asks for both. Which types meet `Eq` and `Ord` is told in [Operators](operators.md). An [interface](structs_and_enums.md#interfaces) can be a bound too.

## Functions as values

```slang run
fun twice(f: fun(i64) -> i64, x: i64) -> i64 {
    return f(f(x));
}

fun add_ten(x: i64) -> i64 { return x + 10; }

fun main() {
    println(f"{twice(add_ten, 1)}");
    println(f"{twice(fun(x: i64) -> i64 { return x * x; }, 3)}");
}
```

```text output
21
81
```
