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

`collections.sort` sorts whatever has `<=>`: an array, a `Vec`, or a part of one. For any other order there is `sort_by`, which takes a function:

```slang run
import std.collections;
import std.core;

fun main() {
    var names = ["pear", "fig", "apple"];
    collections.sort(names[..]);
    println(f"{names}");
    collections.sort_by(names[..], fun(a: *str, b: *str) -> Ordering { return a.len() <=> b.len(); });
    println(f"{names}");

    // `compare_floats` puts NaN last.
    var sizes = [2.5, -1.0];
    collections.sort_by(sizes[..], core.compare_floats);
    println(f"{sizes}");
}
```

```text output
["apple", "fig", "pear"]
["fig", "pear", "apple"]
[-1, 2.5]
```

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

## Elements and what is inside

`v[i]` is an element of a `Vec` or a `Deque`, and `m[key]` the value of a key in a `HashMap`. Both are places, as in an array: they can be read, changed and lent. A missing element or key stops the program; `get` answers with an `Option` instead, and `get_or` with a value of your choice:

```slang run
import std.collections;

fun main() {
    var names = collections.Vec![String]();
    names.push(String("ann"));
    names[0].push_str("e");
    println(f"{names[0]} {names[..].len()}");

    var ages = collections.HashMap![str, i64]();
    _ = ages.insert("anne", 40);
    ages["anne"] += 1;
    println(f"{ages["anne"]} {ages.get_or("bob", 0)}");
}
```

```text output
anne 1
41 0
```

`ages["bob"] = 7` does not add a key: it stops the program, so a misspelled key cannot create a second entry. `insert` adds one.

A type of your own gets brackets from `op []`, which returns a reference to the element. `op []mut` is the one that the compiler calls where the element is changed:

```slang run
struct Board {
    cells: [9]char;

    op [](self: *Self, at: (usize, usize)) -> *char {
        return self.cells[at.0 * 3 + at.1].&;
    }
    op []mut(self: *mut Self, at: (usize, usize)) -> *mut char {
        return self.cells[at.0 * 3 + at.1].&mut;
    }
}

fun main() {
    var board = Board.{ cells: ['.', '.', '.', '.', '.', '.', '.', '.', '.'] };
    board[(1, 2)] = 'x';
    println(f"{board[(1, 2)]} {board[(0, 0)]}");
}
```

```text output
x .
```

`op [..]` and `op [..]mut` do the same for `x[from..to]`, and return a slice.

Some types are only a way to another value: `Owned`, `Rc`, `Arc`, and the guards of `Mutex` and `RefCell`, which the chapters on [memory](memory.md) and [coroutines](coroutines.md) introduce. `guard.*` is that value, and its fields, methods and elements can be used directly. `op deref` and `op deref_mut` give this to a type of your own.

```slang run
import std.collections;
import std.sync;

fun main() {
    const queue = sync.Mutex(collections.Vec![str]());
    {
        var jobs = queue.lock();
        jobs.push("wash");
        jobs.push("dry");
        jobs[0] = "rinse";
    } // Here the guard ends, and others can lock the queue.
    const jobs = queue.lock();
    println(f"{jobs.len()} {jobs[0]}");
}
```

```text output
2 rinse
```

## Loops over a type of your own

A loop goes through an array, a slice, a channel, and everything with `op [..]`, such as `Vec`. `HashMap`, `HashSet` and `Deque` have `op iter` instead, because their elements do not lie side by side. It returns a value with a method `next`, which hands out one element after the other until it returns `None`:

```slang run
import std.collections;

struct Countdown {
    left: i64;

    pub fun next(self: *mut Self) -> Option![i64] {
        if self.left == 0 {
            return Option![i64].None;
        }
        self.left -= 1;
        return Option![i64].Some(self.left + 1);
    }
}

struct Rocket {
    stages: i64;

    op iter(self: *Self) -> Countdown {
        return Countdown.{ left: self.stages };
    }
}

fun main() {
    const rocket = Rocket.{ stages: 3 };
    for n <- rocket {
        println(n);
    }
    // A value with `next` can be used directly.
    for i, n <- Countdown.{ left: 2 } {
        println(f"{i}: {n}");
    }

    var ages = collections.HashMap![str, i64]();
    _ = ages.insert("anne", 40);
    for name, age <- ages {
        println(f"{name} is {age}");
    }
}
```

```text output
3
2
1
0: 2
1: 1
anne is 40
```

A `next` that returns `Option![*T]` lends elements: in the loop, `x` is then the `T` in its place. What is gone through cannot change until the loop is over. The order of a `HashMap` or `HashSet` differs from run to run, so nothing can come to depend on it.

## Keys of a hash map

A struct or an enum can be the key of a `HashMap` as it is, if all its parts can. Floats and references cannot.

```slang run
import std.collections;

struct Square { file: char; rank: i64; }
struct User { name: String; id: i64; }

fun main() {
    var pieces = collections.HashMap![Square, str]();
    _ = pieces.insert(Square.{ file: 'e', rank: 1 }, "king");
    println(f"{pieces.contains(Square.{ file: 'e', rank: 1 })}");

    var ages = collections.HashMap![String, i64]();
    _ = ages.insert(String("ann"), 41);
    println(f"{ages.contains("ann")}");

    var online = collections.HashSet![User]();
    _ = online.insert(User.{ name: String("ann"), id: 1 });
    const ann = User.{ name: String("ann"), id: 1 };
    println(f"{online.contains(ann.&)}");
}
```

```text output
true
true
true
```

Inserting gives the key away. A lookup only looks at it, so it takes a `str` for a `String`, and a reference to a key that cannot be copied.

A type with an `op ==` of its own says what its hash depends on, because two equal values must have the same hash:

```slang run
import std.core;

struct Page {
    number: i64;
    visits: i64; // Says nothing about which page it is.

    op ==(self: *Self, other: *Self) -> bool { return self.number == other.number; }
    op hash(self: *Self, h: *mut core.Hasher) { h.add(self.number.&); }
}

fun main() {
    println(f"{Page.{ number: 3, visits: 0 } == Page.{ number: 3, visits: 9 }}");
}
```

```text output
true
```

If a type is little more than a text or a list, `op borrow(self: *Self) -> str` makes it compare, hash and be looked up like that text.
