# Functions

At the ticket office of a zoo, the same thing happens all day. Somebody says how many people want to go in, and the clerk works out the price. Nobody explains the prices again for each visitor: the clerk knows how to do it, and only the numbers differ.

A **function** is such a piece of work with a name. It is written once, takes what differs from call to call, and gives a result back. In this chapter we run the ticket office, from a simple price to functions that work for every type.

## At a glance

- `fun price(adults: i64) -> i64 { ... }` declares a function with one parameter and a result. `return` gives the result.
- A parameter with a default is given by its name: `ticket("Ada", day: "Monday")`.
- A function cannot change its parameters. To change a variable of the caller, it takes a pointer, `*mut T`.
- `fun largest![T: Ord + Copy](...)` works for every type `T` that can do what `Ord` and `Copy` stand for.
- Functions are values. They can be stored and given to other functions.

## Declaring a function: `fun` and `return`

```slang run
/// What a group pays, in dollars.
fun price(adults: i64, children: i64) -> i64 {
    return adults * 12 + children * 5;
}

fun main() {
    println(f"a family: {price(2, 3)}");
    println(f"a couple: {price(2, 0)}");
}
```

```text output
a family: 39
a couple: 24
```

`adults` and `children` are the **parameters**, each with its type. The type after `->` is that of the result, and `return` ends the function and gives the result to the caller. In the call `price(2, 3)`, the numbers 2 and 3 are the **arguments**, and the first one goes to the first parameter.

Without `->`, a function returns nothing. It does something instead, such as printing, and `main` is one of these. The order of functions in a file does not matter, so `main` could stand first as well.

### Every way out has a value: `S0032`

A type after `->` is a promise, and the compiler checks that every way through the function keeps it. Children under 6 pay nothing, and all others pay 12:

```slang reject=S0032
fun ticket(age: i64) -> i64 {
    if age < 6 { return 0; }
    if age >= 6 { return 12; }
} // S0032: what if neither was true?
```

You know that one of the two conditions always holds. The compiler does not compare conditions, so it sees a way to the closing brace without a `return` ([`S0032`](../errors/S0032.md)). The second condition is not needed anyway:

```slang run
fun ticket(age: i64) -> i64 {
    if age < 6 { return 0; }
    return 12; // everybody who gets here is 6 or older
}

fun main() { println(f"{ticket(4)} and {ticket(40)}"); }
```

```text output
0 and 12
```

The next chapter is about [`if`](control_flow.md#choosing-if-and-else).

## Arguments by name, and defaults

Most visitors come alone, and today. A **default** saves them from saying so:

```slang run
fun ticket(name: str, day: str = "today", people: i64 = 1) {
    println(f"{name}, {day}: {people}");
}

fun main() {
    ticket("Ada");
    ticket("Grace", people: 4);
    ticket("Alan", day: "Monday", people: 2);
}
```

```text output
Ada, today: 1
Grace, today: 4
Alan, Monday: 2
```

A parameter with a default can only be given by its name, so a reader of the call always sees what a value is for:

```slang reject=S0016
fun ticket(name: str, day: str = "today") { println(f"{name}, {day}"); }

fun main() { ticket("Ada", "Monday"); } // S0016: write `day: "Monday"`
```

The other parameters may be named too, as in `ticket(name: "Ada")`. You will meet the same rule where a type is called to make a value: `Vec![i64](cap: 100)` says that 100 is the capacity, and not the first element.

A default may use the parameters before it. Here the end of a piece of text is the end of the whole text, unless the call says otherwise:

```slang run
fun part(text: str, from: usize = 0, to: usize = text.len()) -> str {
    return text[from..to];
}

fun main() {
    println(part("elephant house", from: 9));
    println(part("elephant house", to: 8));
}
```

```text output
house
elephant
```

## Any number of values: `...T`

A function that works on any number of values puts `...` before its last parameter. Inside the function, that parameter is an ordinary [slice](values_and_types.md#many-values-of-one-type-arrays-and-slices) `[]T`. A call passes values directly, or spreads an array or slice that is already there with `...`:

```slang run
fun total(...prices: i64) -> i64 {
    var sum = 0;
    for price <- prices { sum += price; } // for each price, one after the other
    return sum;
}

fun main() {
    println(f"{total(12, 12, 5)} {total()}");
    const today = [39, 24, 12, 5];
    println(f"{total(...today)} in all, {total(...today[..2])} before noon");
}
```

```text output
29 0
80 in all, 63 before noon
```

Neither copies the values. `...today` only tells `total` where they are, so it does not matter whether there are four of them or four million. A container such as a `Vec` is sliced first: `total(...v[..])`. A function can also take a plain slice `prices: []i64` when callers always pass a slice or list.

## Changing something of the caller: `*mut T`

A parameter is a name for what the caller gave, and it cannot be changed:

```slang reject=S0005
fun sell(tickets: i64) {
    tickets -= 1; // S0005: parameters do not change
}
```

This prevents a misunderstanding. If it were allowed, `sell` would change its own copy of the number, and the caller's would stay what it was. A function that should change a variable of the caller has to know where that variable is. It takes a **pointer** to it, `*mut T`:

```slang run
fun sell(tickets: *mut i64, count: i64) {
    tickets.* -= count; // `tickets.*` is the number that `tickets` leads to
}

fun main() {
    var left = 100;
    sell(left.&mut, 3); // `.&mut` makes a pointer that may change `left`
    sell(left.&mut, 1);
    println(f"{left} tickets left");
}
```

```text output
96 tickets left
```

![With an i64, the function gets a copy of the number. With a pointer it gets the place of the variable, and what it changes there changes for the caller.](../images/pointer.svg)

`.&mut` stands in the call, so a reader sees there that `left` may be different afterwards, without looking up `sell`. There is also `*T`, made with `.&`, for looking at a value without changing it. Pointers are also called **references**, and the chapter on [ownership](ownership.md#lending-a-value-t-t-and-str) says how long one may be used.

> [!TIP]
> Give a result back with `return` when you can. A function without pointers is easier to understand, because all that it does is in its result. Several results fit into a [tuple](values_and_types.md#a-few-values-together-tuples).

## One function for many types: `![T]`

The largest of some prices, the longest of some names, the latest of some dates: the work is the same, and only the type differs. A **type parameter** stands for a type that is filled in when the function is used:

```slang run
fun largest![T: Ord + Copy](items: []T, if_empty: T) -> T {
    var best = if_empty;
    for item <- items {
        if item > best { best = item; }
    }
    return best;
}

fun main() {
    println(largest([12, 39, 24], 0)); // T is i64
    println(largest(['z', 'o'], 'a')); // T is char
}
```

```text output
39
z
```

The compiler sees from the arguments what `T` is, and makes one function for each type that is used. So this is as fast as if you had written both by hand. Where the arguments do not tell, write the type: `largest![i64]([], 0)`.

### What a type must be able to do: bounds

What stands after `T:` are **bounds**. `Ord` says that the values of `T` have an order, so that `>` makes sense, and `Copy` that they can be copied, as `best = item` does. The `+` asks for both. Without them, the function could be called with a type that can do neither, and the compiler refuses it ([`S0028`](../errors/S0028.md)):

```slang reject=S0028
fun larger![T: Copy](a: T, b: T) -> T {
    if a > b { return a; } // S0028: nothing says that a `T` can be compared
    return b;
}
```

A function is checked once, where it is written, and may only do what its bounds promise. So a mistake in it shows up there, and not in the program of somebody who uses it.

| Bound | Allows |
| --- | --- |
| `Numeric` | `+`, `-`, `*` and `/` |
| `Ord` | `<`, `<=`, `>`, `>=` and `<=>` |
| `Eq` | `==` and `!=` |
| `Hash` | being the key of a [hash map](collections.md#looking-things-up-hashmap) |
| `Copy` | [being copied](ownership.md#values-that-are-copied-copy) by every use |
| `Word` | being the value of an [`Atomic`](coroutines.md#counting-without-a-lock-atomic), which several coroutines change |
| `Zero` | `T()`, a value to start with, such as `0`; may be left out |

`Zero` is the one bound that you need not write. `T()` can only mean that the function starts with a zero value, so the compiler notes it by itself. Whoever passes a type without one, such as a pointer, is told so at the call ([`S0020`](../errors/S0020.md)):

```slang run
fun total![T: Numeric + Copy](items: []T) -> T {
    var sum = T(); // 0 for an i64, 0.0 for an f64
    for item <- items { sum += item; }
    return sum;
}

fun main() {
    println(total([1, 2, 3]));
    println(total([0.5, 0.25]));
}
```

```text output
6
0.75
```

Which types have an order is told in the chapter on [operators](operators.md#less-and-greater-deriveord), and an [interface](structs_and_enums.md#interfaces) of your own can be a bound too.

## Functions as values: `fun(A) -> B`

On Mondays everything costs half, and in winter two dollars less. Adding up stays the same, and only the change to each price differs. So we give that change to the function, as a function:

```slang run
fun total(prices: []i64, change: fun(i64) -> i64) -> i64 {
    var sum = 0;
    for price <- prices { sum += change(price); }
    return sum;
}

fun half(price: i64) -> i64 { return price / 2; }

fun main() {
    const prices = [12, 12, 5];
    println(total(prices[..], half)); // a function with a name
    println(total(prices[..], fun(price: i64) -> i64 { return price - 2; })); // and one without
}
```

```text output
14
23
```

`fun(i64) -> i64` is a type like any other, that of all functions which take an `i64` and return one. `half` without parentheses is the function itself, and `half(12)` calls it. The second call writes a function right where it is needed, without giving it a name.

Such a function can also use the variables around it, if it lists them in brackets after `fun`:

```slang run
fun apply(price: i64, change: fun(i64) -> i64) -> i64 { return change(price); }

fun main() {
    const discount = 2;
    println(apply(12, fun[discount](price: i64) -> i64 { return price - discount; }));
}
```

```text output
10
```

A function that takes variables along is a **closure**. What the brackets can say is explained in the chapter on [ownership](ownership.md#closures-capturing-variables), since a variable can be copied, lent or given away.

## What to use

| A function that | Takes |
| --- | --- |
| needs a number or another small value | the value, `i64` |
| looks at text or at many values | `str`, `[]T` |
| changes a variable of the caller | `*mut T` |
| needs something that nearly always is the same | a parameter with a default |
| works the same way for many types | a type parameter, `![T]`, with the bounds it needs |
| leaves a part of the work open | a function, `fun(A) -> B` |

## Going on

- Choosing and repeating: [Control flow](control_flow.md).
- Functions that belong to a type: [methods](structs_and_enums.md#methods-self).
- The exact rules: [Control flow and functions](../reference/control_flow_and_ownership.md).
