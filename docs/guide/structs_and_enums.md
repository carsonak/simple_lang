# Structs, enums, and interfaces

Every animal in the zoo has a card at its fence, with a name, an age and a weight. The keeper has a list of meals, where each one is hay, or fish, or nothing today. And there is a rule for the show at noon: whoever can do a trick may take part, seal or parrot.

The first is a thing with several parts, the second is one of several things, and the third asks only what somebody can do. simple_lang has a kind of type for each: **structs**, **enums** and **interfaces**. With them, a program speaks of animals and meals and not only of numbers and texts.

## At a glance

- A `struct` has several values at once, each with a name.
- An `enum` is one of several cases, and a case can carry values. `match` takes it apart.
- Functions inside of a type are its **methods**. `self` is the value that they are called on.
- An `interface` lists methods. A type that has them fits, whether it says so or not.
- There is no inheritance. Types are put together from others, and interfaces say what they have in common.

## Several values with names: `struct`

```slang run
struct Animal {
    name: str;
    age: i64;
    weight: f64; // in kilograms
}

fun main() {
    var rosie = Animal.{ name: "Rosie", age: 9, weight: 3200.0 };
    rosie.age += 1; // a birthday
    println(f"{rosie.name} is {rosie.age} years old");
    println(f"{rosie}"); // a whole struct can be shown too
}
```

```text output
Rosie is 10 years old
Animal.{ name: "Rosie", age: 10, weight: 3200.0 }
```

`Animal` is a type of your own, and `name`, `age` and `weight` are its **fields**. `Animal.{ ... }` makes a value. It names every field, so nobody can mix up the age and the weight, and a forgotten one is an error ([`S0017`](../errors/S0017.md)).

Where the type is clear from what is around it, you can leave its name out: `const rosie: Animal = .{ name: "Rosie", age: 9, weight: 3200.0 };`.

## Methods: `self`

What belongs to an animal can stand inside of its type. Such functions are **methods**, and they are called with a dot:

```slang run
struct Animal {
    name: str;
    weight: f64;

    /// Kilograms of food for one day.
    fun food(self: *Self) -> f64 {
        return self.weight / 20.0;
    }

    fun feed(self: *mut Self) {
        self.weight += self.food() / 10.0;
    }
}

fun main() {
    var rosie = Animal.{ name: "Rosie", weight: 3200.0 };
    println(f"{rosie.name} gets {rosie.food()} kg");
    rosie.feed();
    println(f"and now has {rosie.weight} kg");
}
```

```text output
Rosie gets 160 kg
and now has 3216 kg
```

`self` is the value before the dot, and `Self` is short for the type that the method belongs to. As with [pointers](functions.md#changing-something-of-the-caller-mut-t) in other functions, `self: *Self` only looks at the value, while `self: *mut Self` can change it. In the call you write neither `.&` nor `.&mut`, since the dot does that.

A `const` cannot be fed, because `feed` would change it:

```slang reject=S0005
struct Animal {
    weight: f64;
    fun feed(self: *mut Self) { self.weight += 1.0; }
}

fun main() {
    const rosie = Animal.{ weight: 3200.0 };
    rosie.feed(); // S0005: `feed` changes `rosie`, which is a `const`
    println(rosie.weight);
}
```

## Making a value: `new`

Sometimes making a value takes more than filling in fields, or some fields always start the same. Then write a function `new` in the type. `Type(...)` calls it:

```slang run
struct Animal {
    name: str;
    age: i64;
    visits: i64;

    fun new(name: str, age: i64 = 0) -> Self {
        return Animal.{ name: name, age: age, visits: 0 }; // `visits` always starts at 0
    }

    fun visit(self: *mut Self) -> i64 {
        self.visits += 1;
        return self.visits;
    }
}

fun main() {
    var baby = Animal("Momo"); // calls `new`
    _ = baby.visit();          // `_ =`: the result is not needed here
    println(f"{baby.name}, {baby.age} years, {baby.visit()} visits");
}
```

```text output
Momo, 0 years, 2 visits
```

A type without a `new` can be called too, without arguments: `Animal()` is then the zero value, with `0` or empty text in every field.

> [!NOTE]
> `_ = baby.visit();` throws a result away on purpose. A result that is ignored without a word is an error ([`S0037`](../errors/S0037.md)), because it usually means that somebody forgot something.

## One of several: `enum`

A meal is hay, or a number of fish, or a mix of two things. It is never two of these at once, and a struct with fields for all of them would leave open which ones count. An **enum** lists the cases, its **variants**, and each one carries just what it needs:

```slang run
enum Meal {
    Nothing,
    Hay(f64),       // kilograms
    Fish(i64),      // how many
    Mix(str, str),

    fun show(self: *Self) -> String {
        return match self.* {
            Meal.Nothing => String("a rest day"),
            Meal.Hay(kilos) => f"{kilos} kg of hay",
            Meal.Fish(count) => f"{count} fish",
            Meal.Mix(first, second) => f"{first} with {second}",
        };
    }
}

fun main() {
    for meal <- [Meal.Hay(160.0), Meal.Fish(12), Meal.Mix("fruit", "nuts"), Meal.Nothing] {
        println(meal.show());
    }
}
```

```text output
160 kg of hay
12 fish
fruit with nuts
a rest day
```

`match` finds out which variant it is, and gives names to the values that it carries. `kilos` exists only in the arm of `Hay`, so the program cannot ask a rest day for its kilograms.

The compiler knows all variants, and a `match` has to handle each of them. No `_` is needed, and it is better without one. When somebody adds a variant later, the compiler shows every place that does not know it yet:

```slang reject=S0033
enum Meal { Nothing, Hay(f64), Fish(i64), Insects(i64) } // `Insects` is new

fun has_to_thaw(meal: Meal) -> bool {
    return match meal {
        Meal.Nothing => false,
        Meal.Hay(_) => false,
        Meal.Fish(_) => true,
    }; // S0033: `Insects` is missing
}
```

You already know one enum. `Option`, the type of a value that may be missing, has the variants `Some` and `None`, and the [next chapter](errors.md) is about it.

> [!TIP]
> In a pattern, the name of the enum may be left out: `Fish(count) => ...`. Mind the spelling then. An unknown name without parentheses is not a variant but a new variable, which fits everything. The compiler warns about it with [`W0001`](../errors/W0001.md) and [`W0005`](../errors/W0005.md).

## Structs and enums for any type: `![A, B]`

As a [function](functions.md#one-function-for-many-types-t), a type can leave types open:

```slang run
struct Pair![A, B] {
    first: A;
    second: B;
}

fun main() {
    const house: Pair![str, i64] = .{ first: "elephants", second: 3 };
    println(f"{house.second} {house.first}");
}
```

```text output
3 elephants
```

`Pair![str, i64]` and `Pair![bool, f64]` are two types that have nothing to do with each other, except that you wrote them only once. `Option![T]` and `Vec![T]` are made in the same way.

## Interfaces

A seal and a parrot are different types with different fields. For the show, only one thing matters: can it do a trick? An **interface** lists the methods that somebody needs:

```slang run
interface Performer {
    fun trick(self: *Self) -> str;
}

struct Seal { name: str; fun trick(self: *Self) -> str { return "balances a ball"; } }
struct Parrot { word: str; fun trick(self: *Self) -> str { return self.word; } }

fun announce![T: Performer](who: *T) {
    println(f"And now: {who.trick()}");
}

fun main() {
    const sam = Seal.{ name: "Sam" };
    println(f"Here is {sam.name}!");
    announce(sam.&);
    announce(Parrot.{ word: "Hello, hello!" }.&);
}
```

```text output
Here is Sam!
And now: balances a ball
And now: Hello, hello!
```

`T: Performer` is a bound, like `Ord`, and `announce` works for every type that fits. Neither `Seal` nor `Parrot` had to say that it is a performer. A type with the right methods **fits**, even if it was written before the interface.

A type that does not fit is refused where it is used, and the message says which method is missing:

```slang reject=S0008
interface Performer { fun trick(self: *Self) -> str; }

fun announce![T: Performer](who: *T) { println(who.trick()); }

fun main() { announce(3.&); } // S0008: an `i64` has no method `trick`
```

### Saying that a type fits: `fits`

You can also say it on purpose. A `fits` block holds the methods that belong to an interface:

```slang run
interface Performer { fun trick(self: *Self) -> str; }

struct Seal { name: str; }

fits Performer for Seal {
    fun trick(self: *Self) -> str { return "balances a ball"; }
}

fun main() {
    const sam = Seal.{ name: "Sam" };
    println(f"{sam.name} {sam.trick()}");
}
```

```text output
Sam balances a ball
```

This has two advantages. A reader sees what the methods are for, and a forgotten or misspelled one is reported right here, not where a `Seal` is used one day. The block has every method of the interface and no others.

The type parameters of a type can have bounds in such a block: `fits core.Display for Pair![A: core.Display, B: core.Display] { ... }` says how to show a `Pair` whose parts can both be shown.

### Asking whether a type fits: `T fits I`

A function for every type can treat some of them in a special way. `T fits Performer` is `true` or `false`, and the compiler knows which while it compiles:

```slang run
interface Performer { fun trick(self: *Self) -> str; }

struct Seal { fun trick(self: *Self) -> str { return "balances a ball"; } }
struct Sloth { hours: i64; }

fun describe![T](who: *T) -> str {
    if T fits Performer {
        return who.trick(); // allowed only in this branch
    } else {
        return "looks at you";
    }
}

fun main() {
    println(describe(Seal().&));
    println(describe(Sloth.{ hours: 20 }.&));
}
```

```text output
balances a ball
looks at you
```

`else if T fits Other` asks about a second interface. A `match` does the same with one arm for each type or interface. The pattern `s: *Performer` fits a value whose type fits, and gives it a name. As not every type can have an arm, `_` comes last:

```slang run
interface Performer { fun trick(self: *Self) -> str; }

struct Seal { fun trick(self: *Self) -> str { return "balances a ball"; } }

fun describe![T](who: *T) -> str {
    return match who {
        s: *Performer => s.trick(),
        _ => "looks at you",
    };
}

fun main() {
    println(describe(Seal().&));
    println(describe(42.&));
}
```

```text output
balances a ball
looks at you
```

### Values of different types in one list: `*I` and `Owned![I]`

`announce` is made once for each type that it is called with. That does not help with a list of performers, in which each one has another type. For this, an interface can stand behind a pointer. A `*Performer` lends a value of any type that fits, and an `Owned![Performer]` owns one. Both are made with `as`:

```slang run
import std.collections;
import std.core;

interface Performer { fun trick(self: *Self) -> str; }

struct Seal { fun trick(self: *Self) -> str { return "balances a ball"; } }
struct Parrot { word: String; fun trick(self: *Self) -> str { return self.word[..]; } }

fun announce(who: *Performer) { println(f"And now: {who.trick()}"); }

fun main() {
    const polly = Parrot.{ word: String("Hello, hello!") };
    announce(polly.& as *Performer); // lends `polly`, as something that can do a trick

    var show = collections.Vec![core.Owned![Performer]](); // a list that can grow
    show.push(core.Owned(Seal()) as core.Owned![Performer]);
    show.push(core.Owned(Parrot.{ word: String("Bye!") }) as core.Owned![Performer]);
    for who <- show { println(who.trick()); }
}
```

```text output
And now: Hello, hello!
balances a ball
Bye!
```

Two types in this example come from later chapters. [`Vec`](collections.md) is a list that grows, and [`Owned`](memory.md#recursive-types-owned) keeps a value somewhere else in memory. That is needed because a seal and a parrot have different sizes, while the elements of a list all have the same. For this reason, `Performer` alone is not the type of a variable ([`S0062`](../errors/S0062.md)). The parrot has a `String` now, because an `Owned![Performer]` only takes values that own all they have ([`S0041`](../errors/S0041.md)).

> [!TIP]
> Prefer a type parameter, `![T: Performer]`, when every call has one type. The compiler then knows which method is called, and can make it faster. Take `*Performer` when types are mixed.

### Values whose type is known only while running: `Any` and `Union`

An `Any` holds a value of any type, and a `Union![i64, str]` one of the types that it lists. A `match` finds out what is inside, by type or by interface:

```slang run
interface Performer { fun trick(self: *Self) -> str; }

struct Seal { fun trick(self: *Self) -> str { return "balances a ball"; } }

fun describe(thing: Any) -> str {
    return match thing {
        s: *Performer => s.trick(),
        _: i64 => "is a number",
        _ => "is something else",
    };
}

fun main() {
    println(describe(Seal() as Any));
    println(describe(7 as Any));
    println(describe("hay" as Any));
}
```

```text output
balances a ball
is a number
is something else
```

You will rarely need them. An enum is clearer whenever you know the cases, and the compiler can then check that you handled each one.

## Methods outside of the body

A method can also stand outside of the braces, in any file of the same [module](modules.md). There it may ask more of a type parameter than the type itself does. A `Span` can be made of anything, but only one with an order can say what lies inside:

```slang run
struct Span![T] { low: T; high: T; }

fun Span![T: Ord].contains(self: *Self, x: T) -> bool {
    return x >= self.low and x <= self.high;
}

fun main() {
    const feeding = Span![i64].{ low: 11, high: 13 };
    println(f"{feeding.contains(12)} {feeding.contains(15)}");
}
```

```text output
true false
```

## How much memory a struct takes

You can skip this section and the next until you care about memory or talk to other programs.

`size_of![T]()` gives the bytes of a `T`, and `align_of![T]()` the number that its address is a multiple of. An `i64` stands at a multiple of 8, for example, because processors read it fastest there. A small field in front of a large one would therefore leave bytes unused. The compiler avoids that by storing the fields with the largest alignment first, whatever order you write them in:

```slang run
struct Mixed { flag: bool; count: i64; small: u8; }

@[layout(C)]
struct AsWritten { flag: bool; count: i64; small: u8; }

fun main() {
    println(f"{size_of![Mixed]()} {size_of![AsWritten]()} {align_of![Mixed]()}");
}
```

```text output
16 24 8
```

The program does not notice: fields are still printed, compared and destroyed as they are written. `@[layout(C)]` keeps the written order in memory too, as the language C does. A struct that is passed to a C function needs it.

`slangc build --emit=layout` prints where each field is stored, for every struct and enum of a program, and how many bytes each function needs on the stack:

```text
struct AsWritten: size 24, align 8, 14 unused
     0  flag: bool (1 bytes)
     1  7 unused
     8  count: i64 (8 bytes)
    16  small: u8 (1 bytes)
    17  7 unused
```

To see how much memory a running program asks for, build it with `--count`, or with `--count=alloc,region,coro` for some of the numbers. When it ends, it prints how often it asked for memory and for how many bytes, how many regions it made and how large the largest was, and how many coroutines it started. This goes to standard error, or to the file that the variable `SLANG_PROFILE_OUT` names.

## Fields of a few bits: `packed struct`

File formats, network protocols and hardware often put several small numbers into one byte. In a `packed struct`, each field takes exactly the bits of its type, and the first field takes the lowest ones:

```slang run
packed struct Color { blue: u5; green: u6; red: u5; }

fun main() {
    var c = 0xF81F as u16 as Color; // 16 bits, read as a color
    c.green = 63;
    println(f"{c.red} {c.green} {c.blue} in {size_of![Color]()} bytes");
    println(f"{c as u16}");
}
```

```text output
31 63 31 in 2 bytes
65535
```

The fields can be integers, `bool`, floats and other packed structs. A field that begins in the middle of a byte has no address, so `c.green.&` is an error ([`S0054`](../errors/S0054.md)). Copy it to a variable first.

## What to use

| You have | Use |
| --- | --- |
| several values that belong together | a `struct` |
| one of several cases | an `enum`, and `match` |
| work that belongs to a type | a method |
| a value that takes some care to make | `new` |
| a function for every type that can do something | an `interface` as a bound, `![T: I]` |
| values of different types in one list | `Owned![I]`, or an enum if you know all cases |

## Going on

- Two enums that every program uses: [Missing values and errors](errors.md).
- `==`, `<` and `+` for your own types: [Operators](operators.md).
- The exact rules: [Structs and interfaces](../reference/types_and_structs.md#structs--interfaces-no-class-hierarchy).
