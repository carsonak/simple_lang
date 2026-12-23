# Structs, enums, and interfaces

## Structs

```slang run
struct Point {
    x: f64;
    y: f64;

    fun length(self: *Self) -> f64 {
        return (self.x * self.x + self.y * self.y) ** 0.5;
    }

    fun scale(self: *mut Self, factor: f64) {
        self.x *= factor;
        self.y *= factor;
    }
}

fun main() {
    var p = Point.{ x: 3.0, y: 4.0 };
    p.scale(2.0);
    println(f"{p.length()} {p.x}");
    println(f"{p}");
}
```

```text output
10 6
Point.{ x: 6, y: 8 }
```

A struct groups values under names. `Point.{ ... }` makes one, and names every field. Functions inside of it are methods: `self` is the value before the dot. `*Self` can only look at it, and `*mut Self` can change it.

## Constructors

When making a value takes more than filling in fields, write `new`. `Type(...)` calls it:

```slang run
struct Counter {
    count: i64;
    step: i64;

    fun new(step: i64) -> Self {
        return Counter.{ count: 0, step: step };
    }

    fun next(self: *mut Self) -> i64 {
        self.count += self.step;
        return self.count;
    }
}

fun main() {
    var counter = Counter(5);
    _ = counter.next();
    println(f"{counter.next()}");
}
```

```text output
10
```

`_ =` says that the result is not needed. Without a `new`, `Point()` is the zero value: every field is zero.

## Enums

A value of an enum is one of several variants, and a variant can carry values:

```slang run
enum Shape {
    Dot,
    Circle(f64),
    Box(f64, f64),

    fun area(self: *Self) -> f64 {
        return match self.* {
            Shape.Dot => 0.0,
            Shape.Circle(radius) => 3.14159 * radius * radius,
            Shape.Box(width, height) => width * height,
        };
    }
}

fun main() {
    for shape <- [Shape.Dot, Shape.Circle(1.0), Shape.Box(2.0, 3.5)] {
        println(f"{shape.area():.2f}");
    }
}
```

```text output
0.00
3.14
7.00
```

`match` takes a value apart and gives its parts names. It has to handle every variant. When a variant is added later, the compiler shows each `match` that does not know it yet:

```slang reject=S0033
enum Light { Red, Yellow, Green }

fun may_go(light: Light) -> bool {
    return match light {
        Light.Red => false,
        Light.Green => true,
    };
}
```

## Types for any type

```slang run
struct Pair![A, B] {
    first: A;
    second: B;
}

fun main() {
    const p: Pair![str, i64] = .{ first: "age", second: 36 };
    println(f"{p.first}: {p.second}");
}
```

```text output
age: 36
```

Where the type is known from what is around it, as here, its name can be left out: `.{ ... }`.

## Interfaces

An interface lists methods. Every type that has them fits; a type does not have to say so:

```slang run
interface Named {
    fun name(self: *Self) -> str;
}

struct Dog { title: str; fun name(self: *Self) -> str { return self.title; } }
struct Robot { fun name(self: *Self) -> str { return "robot"; } }

fun greet![T: Named](who: T) {
    println(f"Hello, {who.name()}!");
}

fun main() {
    greet(Dog.{ title: "Rex" });
    greet(Robot());
}
```

```text output
Hello, Rex!
Hello, robot!
```

A type without the method is rejected where it is used:

```slang reject=S0008
interface Named {
    fun name(self: *Self) -> str;
}

fun greet![T: Named](who: T) { println(who.name()); }

fun main() { greet(3); }
```

### Saying that a type fits

A `fits` block says it on purpose, and gathers the methods of the interface:

```slang run
interface Named {
    fun name(self: *Self) -> str;
}

struct Ship { title: str; }

fits Named for Ship {
    fun name(self: *Self) -> str { return self.title; }
}

fun main() { println(Ship.{ title: "Ada" }.name()); }
```

```text output
Ada
```

The block must hold every method of the interface and nothing else, so a missing or misspelled method is reported at the block, not where the type is used later. Bounds on the type's parameters make the fit hold only for some of its instances: `fits core.Display for Pair![A: core.Display, B: core.Display] { ... }` lets a `Pair` be printed when both of its parts can be.

### Asking whether a type fits

`T fits Named` is `true` or `false`, known while compiling. Inside `if T fits Named { ... }`, a value of type `T` has the methods of `Named`, and each instance of the function keeps only the branch that applies to it:

```slang run
interface Named {
    fun name(self: *Self) -> str;
}

struct Ship { title: str; fun name(self: *Self) -> str { return self.title; } }

fun label![T](x: *T) -> str {
    if T fits Named {
        return x.name();
    } else {
        return "(no name)";
    }
}

fun main() {
    const ship = Ship.{ title: "Ada" };
    println(label(ship.&));
    println(label(42.&));
    assert(Ship fits Named);
}
```

```text output
Ada
(no name)
```

`else if T fits Other` tries a second interface, and so on; the first test that holds wins.

The same arms work on a parameter whose type is a type parameter, `x: T` or `x: *T`. There the type is known in each instance, so the instance keeps only the first arm that applies, and `x fits Named` is a constant in it. Such a `match` always needs `_`:

```slang run
interface Named {
    fun name(self: *Self) -> str;
}

struct Ship { title: str; fun name(self: *Self) -> str { return self.title; } }

fun show![T](x: *T) -> str {
    return match x {
        s: *Named => s.name(),
        _ => "(no name)",
    };
}

fun main() {
    const ship = Ship.{ title: "Ada" };
    println(show(ship.&));
    println(show(42.&));
}
```

```text output
Ada
(no name)
```

A value whose type is known only while the program runs, in an `Any` or a `Union![...]`, is taken as an interface by a `match` arm: `s: *Named => s.name()` matches when the value's type fits, and `x fits Named` asks the same question without taking it.

```slang run
interface Named {
    fun name(self: *Self) -> str;
}

struct Ship { title: str; fun name(self: *Self) -> str { return self.title; } }

fun describe(a: Any) -> str {
    return match a {
        s: *Named => s.name(),
        _: i64 => "a number",
        _ => "something else",
    };
}

fun main() {
    const ship = Ship.{ title: "Ada" } as Any;
    println(describe(ship));
    println(describe(7 as Any));
    println(ship fits Named);
}
```

```text output
Ada
a number
true
```

### Values of different types

`greet` is made once for each type that it is called with. A list where each element has another type needs something else: an `Owned![Named]` owns a value of any type that fits, and a `*Named` lends one. Both are made with `as`. (`Vec` is a list that can grow, see [Collections](collections.md), and [`Owned`](memory.md#recursive-types-owned) keeps a value elsewhere in memory.)

```slang run
import std.collections;
import std.core;

interface Shape {
    fun area(self: *Self) -> f64;
}

struct Square { side: f64; fun area(self: *Self) -> f64 { return self.side * self.side; } }
struct Circle { r: f64; fun area(self: *Self) -> f64 { return 3.14 * self.r * self.r; } }

fun show(s: *Shape) {
    println(f"area {s.area()}");
}

fun main() {
    const square = Square.{ side: 1.5 };
    show(square.& as *Shape);

    var all = collections.Vec![core.Owned![Shape]]();
    all.push(core.Owned(Circle.{ r: 1.0 }) as core.Owned![Shape]);
    all.push(core.Owned(Square.{ side: 3.0 }) as core.Owned![Shape]);
    for s <- all {
        println(s.area());
    }
}
```

```text output
area 2.25
3.14
9
```

`Shape` alone is not a type that a variable can have, since values of different types have different sizes. From a `*Shape` there is no way back to the `Square`.

Prefer a type parameter where every call has one type: the call is direct, and the compiler can look inside the method. Take an interface as a value to mix types, or where a large function would otherwise be made many times.

## Methods outside of the body

A method can also stand outside of the braces, in any file of the same module. It may ask more of a type parameter than the type itself does:

```slang run
struct Span![T] { low: T; high: T; }

fun Span![T: Ord].contains(self: *Self, x: T) -> bool {
    return x >= self.low and x <= self.high;
}

fun main() {
    const teens = Span![i64].{ low: 13, high: 19 };
    println(f"{teens.contains(15)} {teens.contains(20)}");
}
```

```text output
true false
```

## How much memory a struct takes

`size_of![T]()` gives the bytes of a `T`, and `align_of![T]()` the number that its address is a multiple of. A field starts at a multiple of its own alignment, so a small field before a large one would leave unused bytes. The compiler therefore stores the fields with the largest alignment first, whatever order they are written in:

```slang run
struct Mixed { flag: bool; count: i64; small: u8; }

@[layout(c)]
struct AsWritten { flag: bool; count: i64; small: u8; }

fun main() {
    println(f"{size_of![Mixed]()} {size_of![AsWritten]()} {align_of![Mixed]()}");
}
```

```text output
16 24 8
```

The program still sees the fields as written: they are printed, compared and destroyed in that order. `@[layout(c)]` keeps the written order, as C does; a struct that is passed to a C function needs it.

`slangc build --emit=layout` prints where each field is stored, for every struct and enum of a program, and how many bytes each function needs on the stack:

```text
struct AsWritten: size 24, align 8, 14 unused
     0  flag: bool (1 bytes)
     1  7 unused
     8  count: i64 (8 bytes)
    16  small: u8 (1 bytes)
    17  7 unused
```

To see how much memory a running program asks for, build it with `--count`, or `--count=alloc,region,coro` for some of the numbers. When it ends, it prints the number of allocations and their bytes, regions made and their largest size, and coroutines started, to standard error, or to the file that the variable `SLANG_PROFILE_OUT` names.

## Packed structs

File formats, network protocols and hardware often put several small numbers into one byte. In a `packed struct` each field takes exactly the bits of its type, the first field the lowest ones:

```slang run
packed struct Color { blue: u5; green: u6; red: u5; }

fun main() {
    var c = 0xF81F as u16 as Color;
    c.green = 63;
    println(f"{c.red} {c.green} {c.blue} in {size_of![Color]()} bytes");
    println(f"{c as u16}");
}
```

```text output
31 63 31 in 2 bytes
65535
```

Its fields can be integers, `bool`, floats and other packed structs. Such a field has no address, so `c.green.&` is an error (`S0054`): copy it to a variable first.
