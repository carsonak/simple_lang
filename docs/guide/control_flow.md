# Control flow

## `if`

```slang run
fun size_of_number(n: i64) -> str {
    if n < 10 {
        return "small";
    } else if n < 1000 {
        return "medium";
    } else {
        return "large";
    }
}

fun main() {
    println(f"{size_of_number(7)} {size_of_number(70)}");
}
```

```text output
small medium
```

The condition is a `bool`. Conditions are combined with `and`, `or`, and `not`.

## `for`

`for` is the only loop, in four forms:

```slang run
fun main() {
    for i <- 0..3 { print(f"{i} "); }           // each of 0, 1, 2
    for i <- (10..0).by(-5) { print(f"{i} "); } // 10, 5
    for _ <- 0..2 { print("hey "); }             // twice, without a number
    for name <- ["Ada", "Bo"] { print(f"{name} "); }

    var n = 27;
    var steps = 0;
    for n != 1 {                                // as long as this is true
        n = if n % 2 == 0 { yield n / 2; } else { yield 3 * n + 1; };
        steps += 1;
    }
    println(f"{steps}");

    for var k = 1; k < 100; k *= 3 { print(f"{k} "); }
    for {                                       // until break or return
        n += 1;
        if n == 5 { break; }
    }
    println(f"{n}");
}
```

```text output
0 1 2 10 5 hey hey Ada Bo 111
1 3 9 27 81 5
```

`for i, x <- items` also counts. `items` can also be a collection: `for x <- list`, or `for key, value <- map`. `break` leaves the loop, and `continue` goes on with the next round.

`then` after a loop runs when nothing broke out of it. It answers "was it found?" without a variable:

```slang run
fun main() {
    const numbers = [4, 8, 15];
    for n <- numbers {
        if n % 2 == 1 { println(f"{n} is odd"); break; }
    } then {
        println("all even");
    }
}
```

```text output
15 is odd
```

`finally { ... }` runs in any case.

## Blocks that give a value

`if`, `match`, and plain blocks can give a value. `yield` says which:

```slang run
fun main() {
    const temperature = 31;
    const word = if temperature > 25 { yield "warm"; } else { yield "cool"; };
    const area = {
        const width = 4;
        const height = 5;
        yield width * height;
    };
    println(f"{word} {area}");
}
```

```text output
warm 20
```

Every path has to yield. An `if` used as a value therefore needs an `else`:

```slang reject=S0032
fun main() {
    const n = 3;
    const word = if n > 2 { yield "many"; };
    println(word);
}
```

## Labels

A name with a colon in front marks a loop or block, so that an inner one can leave it:

```slang run
fun main() {
    :rows for row <- 0..5 {
        for column <- 0..5 {
            if row * column == 6 {
                println(f"{row} {column}");
                break :rows;
            }
        }
    }
}
```

```text output
2 3
```

## `match`

`match` compares a value with patterns, one after the other. All cases have to be there; `_` stands for the rest:

```slang run
fun name(n: i64) -> str {
    return match n {
        0 => "zero",
        1 => "one",
        _ => "many",
    };
}

fun main() { println(f"{name(1)} {name(12)}"); }
```

```text output
one many
```

Without the last line the program is rejected:

```slang reject=S0033
fun name(n: i64) -> str {
    return match n {
        0 => "zero",
        1 => "one",
    };
}
```

`match` is most useful with [enums](structs_and_enums.md#enums).
