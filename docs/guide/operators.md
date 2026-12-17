# Operators

## Equal

`==` works for most types without a word about it. Two structs are equal when all their fields are, two enums when they are the same variant with the same content. Tuples, arrays and slices are compared element by element:

```slang run
struct Point { x: i64; y: i64; }

fun main() {
    const home = Point.{ x: 1, y: 2 };
    println(f"{home == Point.{ x: 1, y: 2 }} {home != Point.{ x: 1, y: 3 }}");
    println(f"{[1, 2] == [1, 2]} {("a", 1) == ("b", 1)}");
}
```

```text output
true true
true false
```

A reference is an address: `p == q` asks whether both lead to the same place, and `p.* == q.*` whether the values there are equal.

## Less and greater

Whether one value comes before another depends on what the type is for, so a struct or an enum says it. `@[derive(Ord)]` compares the fields one after the other, as they are declared, up to the first difference:

```slang run
@[derive(Ord)]
struct Version { major: i64; minor: i64; }

@[derive(Ord)]
enum Level { Info, Warning, Failure }

fun main() {
    println(f"{Version.{ major: 1, minor: 9 } < Version.{ major: 2, minor: 0 }}");
    println(f"{Level.Failure > Level.Warning}");
    println(f"{3 <=> 4}");
}
```

```text output
true
true
Ordering.Less
```

`<=>` answers with an `Ordering`: `Less`, `Equal` or `Greater`. The other four comparisons come from it. Floats have `<`, but no `<=>`, since NaN is neither less than, equal to, nor greater than anything.

## Operators of your own

Where the parts do not say it, the type does. `op` is like `fun`, with a symbol for a name:

```slang run
struct Money {
    cents: i64;

    op +(self: *Self, other: *Self) -> Self {
        return Money.{ cents: self.cents + other.cents };
    }
    op -(self: *Self) -> Self {
        return Money.{ cents: -self.cents };
    }
}

struct Task {
    priority: i64;
    name: str;

    // The most important one first.
    op <=>(self: *Self, other: *Self) -> Ordering {
        return other.priority <=> self.priority;
    }
}

fun main() {
    var sum = Money.{ cents: 250 } + Money.{ cents: 50 };
    sum += Money.{ cents: 5 };
    println(f"{sum.cents} {(-sum).cents}");
    const bugs = Task.{ priority: 9, name: "bugs" };
    println(f"{bugs < Task.{ priority: 1, name: "lunch" }}");
}
```

```text output
305 -305
true
```

- Both sides have the same type, and the operator only looks at them. So `a + b` leaves `a` and `b` as they were.
- `==`, `<=>`, `+ - * / %`, `& | ^ << >>` and `-` or `~` before a value can be defined. `!=` follows from `==`, and `<` from `<=>`, so they can never disagree.
- `a += b` is `a = a + b`. If `a` can be changed in place, which saves making a new value, define `op +=(self: *mut Self, other: *Self)` too.
- Where an operator needs something of a type parameter, write it outside: `op Pair![A: Ord, B].<=>(self: *Self, other: *Self) -> Ordering { ... }`.
