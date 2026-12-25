# Operators

Two friends play cards. Are these two the same card? Is a queen higher than a ten? How many points do both hands have together? They ask these questions all the time, and they mean `==`, `<` and `+`, only for cards and not for numbers.

simple_lang lets your own types answer such questions. Many answers come by themselves, some with a single line, and the rest is a small function. In this chapter we make cards, scores and boards that can be compared, added, sorted and looped over like the types that are built in.

## At a glance

- `==` works for structs, enums, tuples and arrays without any help.
- `@[derive(Ord)]` gives a type an order, so that `<`, `>` and `sort` work.
- `op +(self: *Self, other: *Self) -> Self { ... }` defines an operator for your own type.
- `op []`, `op iter` and `op deref` do the same for `x[i]`, for loops, and for types that lead to another value.
- A struct can be the key of a `HashMap` if all of its parts can.

## Equal: `==`

Two structs are equal when all their fields are, and two enums when they are the same variant with the same content. Tuples, arrays and slices are compared element by element:

```slang run
enum Suit { Clubs, Diamonds, Hearts, Spades }

struct Card { suit: Suit; rank: i64; }

fun main() {
    const queen = Card.{ suit: Suit.Hearts, rank: 12 };
    println(queen == Card.{ suit: Suit.Hearts, rank: 12 });
    println(queen != Card.{ suit: Suit.Spades, rank: 12 });
    println(f"{[1, 2] == [1, 2]} {("a", 1) == ("b", 1)}");
}
```

```text output
true
true
true false
```

> [!NOTE]
> A pointer holds an address. So `p == q` asks whether both lead to the same place, and `p.* == q.*` whether the values there are equal.

## Less and greater: `@[derive(Ord)]`

Whether a queen beats a ten depends on the game, so the compiler does not guess. `@[derive(Ord)]` says that the usual order is right. For a struct, that is to compare the first field, then the second if the first ones are equal, and so on. For an enum it is the order in which the variants are written:

```slang run
import std.collections;

@[derive(Ord)]
enum Suit { Clubs, Diamonds, Hearts, Spades }

@[derive(Ord)]
struct Card { rank: i64; suit: Suit; } // `rank` first, since it matters more

fun main() {
    const ten = Card.{ rank: 10, suit: Suit.Spades };
    const queen = Card.{ rank: 12, suit: Suit.Hearts };
    println(f"{queen > ten} {Suit.Clubs < Suit.Hearts}");

    var hand = [queen, ten, Card.{ rank: 10, suit: Suit.Clubs }];
    collections.sort(hand[..]);
    for card <- hand { println(f"{card.rank} of {card.suit}"); }
}
```

```text output
true true
10 of Suit.Clubs
10 of Suit.Spades
12 of Suit.Hearts
```

Behind all four comparisons stands one operator, `<=>`. It gives an `Ordering`, an enum with the variants `Less`, `Equal` and `Greater`. `3 <=> 4` is `Ordering.Less`, for example.

For any other order there is `sort_by`, which takes a function that compares two elements:

```slang run
import std.collections;
import std.core;

fun main() {
    var players = ["Grace", "Bo", "Ada"];
    collections.sort_by(players[..], fun(a: *str, b: *str) -> Ordering {
        return a.len() <=> b.len(); // the shortest name first
    });
    println(f"{players}");

    var points = [2.5, -1.0];
    collections.sort_by(points[..], core.compare_floats); // floats have no `<=>`
    println(f"{points}");
}
```

```text output
["Bo", "Ada", "Grace"]
[-1.0, 2.5]
```

Floats can be compared with `<`, but they have no `<=>`. One of them is NaN, "not a number", which is neither less than, equal to, nor greater than anything, so a list with it has no order. `core.compare_floats` settles this by putting NaN last.

## Operators of your own: `op`

`op` is like `fun`, with a symbol instead of a name. Here a score can be added to another one, and a player's own rule says who is ahead:

```slang run
struct Score {
    points: i64;
    tricks: i64;

    op +(self: *Self, other: *Self) -> Self {
        return Score.{ points: self.points + other.points, tricks: self.tricks + other.tricks };
    }

    op -(self: *Self) -> Self { // one operand: the minus sign in front of a value
        return Score.{ points: -self.points, tricks: -self.tricks };
    }

    op <=>(self: *Self, other: *Self) -> Ordering {
        return self.points <=> other.points; // tricks do not count here
    }
}

fun main() {
    const first = Score.{ points: 40, tricks: 3 };
    var ada = first + Score.{ points: 25, tricks: 1 };
    ada += Score.{ points: 5, tricks: 0 }; // works too, once there is a `+`
    println(f"{ada.points} points, {(-first).points} to take back");
    println(ada > Score.{ points: 60, tricks: 9 });
}
```

```text output
70 points, -40 to take back
true
```

Both sides have the same type, and the operator only looks at them, so `a + b` never changes `a` or `b`. You can define `+ - * / %`, `& | ^ << >>`, `==`, `<=>`, and `-` and `~` in front of a value. The others follow: `!=` from `==`, and `<` from `<=>`, so they can never contradict each other.

> [!TIP]
> Define an operator only where everybody expects it. That two scores can be added needs no explanation. What `player + card` does is anybody's guess, and a method with a name is better.

Two things are for later, when you need them. `a += b` means `a = a + b`, and if changing `a` in place saves work, define `op +=(self: *mut Self, other: *Self)` as well. And an operator that needs something of a type parameter is written outside of the type: `op Pair![A: Ord, B].<=>(self: *Self, other: *Self) -> Ordering { ... }`.

## Elements: `op []`

In a `Vec` or an array, `x[i]` is a place. You can read it, change it, and lend it. A type of your own gets brackets with `op []`, which returns a pointer to the element. `op []mut` is the one that the compiler calls when the element is changed:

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
    var board = Board.{ cells: ['.'; 9] };
    board[(1, 2)] = 'x'; // `op []mut`: row 1, column 2
    for row <- 0 as usize..3 {
        println(f"{board[(row, 0)]}{board[(row, 1)]}{board[(row, 2)]}"); // `op []`
    }
}
```

```text output
...
..x
...
```

What stands in the brackets can have any type, here a tuple of row and column. `op [..]` and `op [..]mut` do the same for `x[from..to]`, and return a slice.

## Loops over a type of your own: `op iter` and `next`

`for` works with everything that has a method `next`. It hands out one element after the other as `Some(element)`, and `None` when there are no more. If a type is not such a value itself, `op iter` makes one:

```slang run
struct Countdown {
    left: i64;

    pub fun next(self: *mut Self) -> Option![i64] {
        if self.left == 0 { return Option.None; } // ends the loop
        self.left -= 1;
        return Option.Some(self.left + 1);
    }
}

struct Game {
    rounds: i64;

    op iter(self: *Self) -> Countdown { return Countdown.{ left: self.rounds }; }
}

fun main() {
    const game = Game.{ rounds: 3 };
    for left <- game { println(f"rounds left: {left}"); }     // calls `op iter`, then `next`
    for i, n <- Countdown.{ left: 2 } { println(f"{i}: {n}"); } // has `next` itself
}
```

```text output
rounds left: 3
rounds left: 2
rounds left: 1
0: 2
1: 1
```

This is how `HashMap`, `HashSet` and `Deque` work with loops. A `Vec` has `op [..]`, and a loop goes through that slice. If `next` returns an `Option![*T]`, it lends its elements, and in the loop you use them like a `T`. While a loop goes through something, it cannot be changed.

## Keys of a hash map: `Hash`

A struct or an enum can be the key of a `HashMap`, or an element of a `HashSet`, without any help. All its parts have to be able to, which excludes floats and references other than `str`:

```slang run
import std.collections;

enum Suit { Clubs, Diamonds, Hearts, Spades }
struct Card { suit: Suit; rank: i64; }

fun main() {
    var holder = collections.HashMap![Card, str](); // who has which card
    _ = holder.insert(Card.{ suit: Suit.Hearts, rank: 12 }, "Ada");
    println(holder[Card.{ suit: Suit.Hearts, rank: 12 }]);
    println(holder.contains(Card.{ suit: Suit.Clubs, rank: 2 }));

    var points = collections.HashMap![String, i64]();
    _ = points.insert(String("Ada"), 70); // the map owns its key
    println(points["Ada"]);               // looking it up takes any text
}
```

```text output
Ada
false
70
```

Inserting gives the key to the map. Looking something up only needs to compare, so it takes a `str` where the keys are `String`. For other keys that cannot be copied it takes a reference, `key.&`.

A map finds its entries through a **hash**, a number that is computed from the key. Equal keys must have the same hash, or the map would look in the wrong place. If you define `==` yourself, say with `op hash` what counts:

```slang run
import std.core;

struct Player {
    name: str;
    games: i64; // says nothing about who it is

    op ==(self: *Self, other: *Self) -> bool { return self.name == other.name; }
    op hash(self: *Self, h: *mut core.Hasher) { h.add(self.name.&); } // only the name, too
}

fun main() {
    println(Player.{ name: "Ada", games: 3 } == Player.{ name: "Ada", games: 9 });
}
```

```text output
true
```

If a type is little more than a text or a list, `op borrow(self: *Self) -> str` makes it compare, hash and be looked up like that text.

## Types that lead to another value: `op deref`

Some types are only a way to another value. The box `Owned` is one, and so are `Rc` and the guards of a `Mutex`, which the chapters on [memory](memory.md) and [coroutines](coroutines.md) introduce. `x.*` is the value that they lead to, and its fields, methods and elements can be used directly. `op deref` and `op deref_mut` give this to a type of your own:

```slang run
struct Deck { cards: i64; fun is_empty(self: *Self) -> bool { return self.cards == 0; } }

struct Sealed {
    deck: Deck;
    op deref(self: *Self) -> *Deck { return self.deck.&; } // to look, but not to change
}

fun main() {
    const box = Sealed.{ deck: Deck.{ cards: 52 } };
    println(f"{box.cards} {box.is_empty()} {box.*.cards}"); // `cards` is a field of the `Deck`
}
```

```text output
52 false 52
```

## What to use

| You want | Write |
| --- | --- |
| to compare two values for equality | nothing, `==` is there |
| the usual order | `@[derive(Ord)]` |
| an order of your own | `op <=>`, or `sort_by` for one place |
| `a + b` | `op +` |
| `x[i]` | `op []`, and `op []mut` to change it |
| `for y <- x` | `op iter`, or `next` |
| a key of a map | nothing, or `op hash` next to an `op ==` |

## Going on

- Who may use a value, and for how long: [Ownership and references](ownership.md).
- The exact rules: [Generics and operators](../reference/generics_and_pointers.md).
