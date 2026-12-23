# Control flow

A walk through a zoo is full of decisions. If it rains, go to the aquarium first. Look at each of the monkeys. Keep walking until you find a bench. When a sign says "seals", feed them fish, and when it says "elephants", hay.

Programs make the same decisions with a handful of words: `if` chooses, `for` repeats, and `match` picks the case that fits. This chapter is one walk with all of them.

## At a glance

- `if condition { ... } else { ... }` chooses between two ways. The condition is a `bool`, without parentheses.
- `for` is the only loop. It goes through a range or a list, runs while a condition holds, or runs until a `break`.
- `match` compares a value with patterns, and the compiler checks that no case is missing.
- A block can give a value, and `yield` says which: `const word = if rain { yield "wet"; } else { yield "dry"; };`

## Choosing: `if` and `else`

```slang run
fun advice(degrees: i64, rain: bool) -> str {
    if rain {
        return "start with the aquarium";
    } else if degrees > 30 {
        return "look for the penguins in the shade";
    } else {
        return "take the long way";
    }
}

fun main() {
    println(advice(18, true));
    println(advice(33, false));
    println(advice(18, false));
}
```

```text output
start with the aquarium
look for the penguins in the shade
take the long way
```

The conditions are tried from the top, and the first that is true decides. The rest is skipped, so at 33 degrees *and* rain, the answer is the aquarium. `else if` can be repeated as often as you like, and `else` may be left out when there is nothing else to do.

A condition has to be a `bool`. `if visitors { ... }` with a number is an error ([`S0010`](../errors/S0010.md)): write what you mean, such as `if visitors > 0`.

Several conditions are combined with `and`, `or` and `not`. Both `and` and `or` look at the right side only if it still matters, which is useful when the right side only makes sense after the left one:

```slang run
fun starts_with_seal(signs: []str) -> bool {
    return signs.len() > 0 and signs[0] == "seals"; // an empty list has no signs[0]
}

fun main() { println(f"{starts_with_seal(["seals", "bears"])} {starts_with_seal([])}"); }
```

```text output
true false
```

## Repeating: `for`

Other languages have several words for loops. simple_lang has one, `for`, and what comes after it says how often to repeat.

### Each number of a range: `a..b`

```slang run
fun main() {
    print("gates:");
    for gate <- 1..4 { print(f" {gate}"); } // 1, 2, 3: the end is not included
    println("");
    print("minutes left:");
    for minute <- (15..0).by(-5) { print(f" {minute}"); } // backwards, in steps of 5
    println("");
    for _ <- 0..3 { print("hop!"); } // three times, without a number
    println("");
}
```

```text output
gates: 1 2 3
minutes left: 15 10 5
hop!hop!hop!
```

Read `<-` as "from": `gate` takes one number after the other from the range. `print` is `println` without the end of the line. The end of a range is not part of it, so `0..n` runs exactly `n` times, and fits the positions of a list with `n` elements.

### Each element of a list

```slang run
fun main() {
    const monkeys = ["Coco", "Kiki", "Bobo"];
    for name <- monkeys { println(name); }
    for i, name <- monkeys { println(f"{i + 1}. {name}"); } // with its position, from 0
}
```

```text output
Coco
Kiki
Bobo
1. Coco
2. Kiki
3. Bobo
```

With two names before the `<-`, the first one counts. This works for arrays and slices, for the characters of a text, and for the [collections](collections.md) of the standard library.

### As long as something is true, and without an end

```slang run
fun main() {
    var hay = 100;
    var days = 0;
    for hay >= 30 { // checked before each round
        hay -= 30;
        days += 1;
    }
    println(f"enough for {days} days, {hay} left");

    var steps = 0;
    for { // without an end of its own
        steps += 1;
        if steps == 7 { break; } // leaves the loop
    }
    println(f"a bench after {steps} steps");
}
```

```text output
enough for 3 days, 10 left
a bench after 7 steps
```

> [!NOTE]
> There is a fourth form with three parts, as in C: `for var k = 1; k < 100; k *= 3 { ... }` starts with 1, goes on while `k` is less than 100, and multiplies it by 3 after each round. Take it when the steps are not all the same.

### Leaving early: `break` and `continue`

`break` ends the loop, and `continue` ends only this round and goes on with the next one:

```slang run
fun main() {
    const cages = ["parrots", "empty", "owls", "exit", "office"];
    for cage <- cages {
        if cage == "empty" { continue; } // nothing to see, on to the next
        if cage == "exit" { break; }     // the walk is over
        println(f"look at the {cage}");
    }
}
```

```text output
look at the parrots
look at the owls
```

### When a loop came to its end: `then`

Searching is a common reason for a loop. After it, you want to know whether it found something. A `then` block after a loop runs when the loop came to its end, and is skipped when a `break` or `return` left it:

```slang run
fun look_for(wanted: str) {
    for name <- ["Coco", "Kiki", "Bobo"] {
        if name == wanted {
            println(f"{name} is here");
            break;
        }
    } then {
        println(f"no {wanted} today"); // only without a `break`
    }
}

fun main() {
    look_for("Kiki");
    look_for("Momo");
}
```

```text output
Kiki is here
no Momo today
```

In other languages this needs a variable, `found`, that somebody has to keep up to date. There is also `finally { ... }`, which runs after the loop in every case.

## Leaving two loops at once: labels

A `break` leaves the innermost loop. Here a loop goes through the rows of a map, and another one through the places of each row. When the bench is found, both should end, so the outer one gets a name, a **label**:

```slang run
fun main() {
    const map = ["..~..", ".b...", "....."];
    :rows for y, row <- map {
        for x, place <- row {
            if place == 'b' {
                println(f"a bench at {x}, {y}");
                break :rows; // leaves both loops
            }
        }
    }
}
```

```text output
a bench at 1, 1
```

A label starts with a colon, in front of the loop and after `break`. `continue :rows` goes on with the next row.

## Blocks that give a value: `yield`

An `if` can choose between two values as well as between two ways:

```slang run
fun main() {
    const degrees = 31;
    const drink = if degrees > 25 { yield "lemonade"; } else { yield "tea"; };
    const fence = {
        const width = 40;   // these names exist only in the block
        const length = 25;
        yield 2 * (width + length);
    };
    println(f"{drink}, and {fence} m of fence");
}
```

```text output
lemonade, and 130 m of fence
```

`yield` ends the block and gives its value, as `return` does for a function. This lets `drink` be a `const`. Without it, you would need a `var` that starts with something and is then changed.

A block that is used as a value has to yield on every path, for the same reason that a function has to return on every path. So this `if` needs an `else`:

```slang reject=S0032
fun main() {
    const degrees = 31;
    const drink = if degrees > 25 { yield "lemonade"; }; // S0032: and at 20 degrees?
    println(drink);
}
```

## Choosing between many cases: `match`

`match` compares a value with **patterns**, from the top, and takes the first that fits. It can give a value, like `if`. A short way to write that is an arrow, `=>`:

```slang run
fun food(sign: str) -> str {
    return match sign {
        "seals" => "fish",
        "elephants" => "hay",
        _ => "nothing, please", // everything else
    };
}

fun main() {
    for sign <- ["elephants", "seals", "lions"] { println(f"{sign}: {food(sign)}"); }
}
```

```text output
elephants: hay
seals: fish
lions: nothing, please
```

The pattern `_` fits everything. Leave it out, and the compiler refuses the program, because there are signs that no case is for:

```slang reject=S0033
fun food(sign: str) -> str {
    return match sign {
        "seals" => "fish",
        "elephants" => "hay",
    }; // S0033: what about all other texts?
}
```

This is the difference to a chain of `if` and `else if`. A `match` is complete, or the program does not compile. A case can also be a block that does something, and then there is no value:

```slang run
fun main() {
    const visitors = 3;
    match visitors {
        0 => { println("nobody is here"); }
        1 => { println("one visitor"); }
        _ => { println("many visitors"); }
    }
}
```

```text output
many visitors
```

`match` shows its full strength with [enums](structs_and_enums.md#one-of-several-enum), types that you define by listing their cases.

## What to use

| You want to | Write |
| --- | --- |
| choose between two or three ways | `if`, `else if`, `else` |
| choose by the value of one thing | `match` |
| choose between two values | `const x = if c { yield a; } else { yield b; };` |
| repeat `n` times | `for _ <- 0..n` |
| do something with each element | `for x <- items`, or `for i, x <- items` with the position |
| repeat while something holds | `for condition` |
| repeat until something happens | `for { ... }` with a `break` |
| search, and know whether you found it | `for ... { ... break; } then { ... }` |

## Going on

- Types with parts and with cases: [Structs, enums, and interfaces](structs_and_enums.md).
- The exact rules: [Control flow](../reference/control_flow_and_ownership.md) and [patterns](../reference/matching_and_warnings.md).
