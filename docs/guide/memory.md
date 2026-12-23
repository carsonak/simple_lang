# Sharing and memory

One owner for each value, and references for everybody else: with these rules from the chapter on [ownership](ownership.md) you can write most programs. This chapter is about the rest. We look at values that contain others of their own kind, values with several owners, values that change although they are shared, and many small values that end together.

You need none of this for a first program. Come back when the compiler, or a design, asks for it.

## At a glance

- `core.Owned![T]` keeps one value elsewhere in memory. It still has one owner.
- `core.Rc![T]` gives a value several owners and counts them. `sync.Arc![T]` does the same between coroutines.
- `core.Cell![T]` and `core.RefCell![T]` let a value change although others can see it.
- A `region` block is memory for many values that end at the same time.

Each of them gives up a little of what plain ownership has: its simplicity, or a check that happens before the program runs. So take the first one in this list that does the job.

## Recursive types: `Owned`

A family tree is made of people, and each of them has a mother, who is a person too. Written down like that, it does not work:

```slang reject=S0021
struct Person {
    name: str;
    mother: Option![Person]; // S0021: a person in a person in a person...
}
```

A struct lies in one piece of memory, with all its fields in it. A `Person` that contains a `Person` would never end, so the compiler cannot say how large it is ([`S0021`](../errors/S0021.md)).

`core.Owned` puts a value somewhere else in memory, and keeps only its address. An address always has the same size, however large the value is:

```slang run
import std.core;

struct Person {
    name: str;
    mother: Option![core.Owned![Person]]; // an address, or nothing
}

fun main() {
    const eve = Person.{ name: "Eve", mother: Option.None };
    const ann = Person.{ name: "Ann", mother: Option.Some(core.Owned(move eve)) };
    match ann.mother {
        Some(mother) => { println(f"{ann.name} is the daughter of {mother.name}"); }
        None => { println(f"nobody knows the mother of {ann.name}"); }
    }
} // `ann` ends here, and Eve with her
```

```text output
Ann is the daughter of Eve
```

As the name says, there is still one owner: Eve belongs to Ann's field, and ends with it. `mother.name` works as if `mother` were the person herself, because `Owned` hands on the use of fields and methods to the value.

A collection does the same job. `children: collections.Vec![Person]` needs no `Owned`, because a `Vec` keeps its elements elsewhere anyway:

```slang run
import std.collections;

struct Person { name: str; children: collections.Vec![Person]; }

fun main() {
    var eve = Person.{ name: "Eve", children: collections.Vec![Person]() };
    eve.children.push(Person.{ name: "Ann", children: collections.Vec![Person]() });
    println(f"{eve.children[0].name} is a child of {eve.name}");
}
```

```text output
Ann is a child of Eve
```

## Shared ownership: `Rc`

Sometimes nobody can say which part of a program will need a value the longest. Take two readers of the same book: whoever finishes last puts it away. `core.Rc`, short for *reference counted*, lets a value have several owners. It counts them, and the value ends with the last one:

```slang run
import std.core;

struct Book {
    title: String;
    fun drop(self: *mut Self) { println(f"{self.title} goes back to the shelf"); }
}

struct Reader { name: str; book: core.Rc![Book]; }

fun main() {
    const book = core.Rc(Book.{ title: String("Atlas") }); // 1 owner
    const ann = Reader.{ name: "Ann", book: book.dup() };  // 2 owners, still one book
    {
        const bob = Reader.{ name: "Bob", book: move book }; // `move` adds none
        println(f"{ann.name} and {bob.name} read {bob.book.title}");
    } // Bob ends: 1 owner is left
    println(f"{ann.name} still reads {ann.book.title}");
} // Ann ends: nobody is left, and `drop` runs
```

```text output
Ann and Bob read Atlas
Ann still reads Atlas
Atlas goes back to the shelf
```

`book.dup()` does not copy the book. It makes one more owner of the same one, which costs about as much as adding one to a number. The count stands beside the book in memory, and `book.strong_count()` reads it:

![Two readers own one book, and the count is 2. When Bob ends, the count is 1. When Ann ends, the count is 0 and drop runs.](../images/rc_owners.svg)

Use `Rc` when there really are several owners, and not to silence a compiler error. A program in which everything belongs to everybody is hard to follow.

> [!WARNING]
> `Rc` only counts. When two values own each other through an `Rc`, each of them keeps the other one's count at 1, even after the rest of the program has let go of both. Their destructors then never run, and their memory is not given back until the program ends. Nothing searches for such circles. Let one of the two hold something weaker, such as a name or an index, or make the values [in a region](memory.md#values-that-lead-to-each-other).

### Between coroutines: `Arc`

The count of an `Rc` is an ordinary number. If two [coroutines](coroutines.md) changed it at the same moment, one of the changes could be lost, so the compiler does not let an `Rc` go from one to the other:

```slang reject=S0043
import std.core;

fun length(title: core.Rc![String]) -> usize { return title.len(); }

fun main() {
    const title = core.Rc(String("Atlas"));
    const task = cor length(title.dup()); // S0043: an `Rc` belongs to one coroutine
    println(wait task);
}
```

`Arc`, from `std.sync`, is the same thing with an *atomic* count, which stays right however many coroutines change it. That makes `dup` a little slower, which is the only reason to have both. `cor` in this example starts a call that runs beside the rest of the program, and `wait` gets its result; the [next chapter](coroutines.md) is about them.

```slang run
import std.sync;

struct Recipe { dish: String; minutes: i64; }

fun card(recipe: sync.Arc![Recipe]) -> String {
    return f"{recipe.dish} takes {recipe.minutes} minutes";
}

fun main() {
    const recipe = sync.Arc(Recipe.{ dish: String("bread"), minutes: 45 });
    const task = cor card(recipe.dup()); // one more owner, for the task
    println(wait task);
    println(f"{recipe.strong_count()} owner left"); // the task has ended, and its share with it
}
```

```text output
bread takes 45 minutes
1 owner left
```

An `Arc` only lends its value for reading. To change what several coroutines share, put a [`Mutex`](coroutines.md#sharing-with-a-lock-mutex) into it: `sync.Arc![sync.Mutex![T]]`.

## Changing what is shared: `Cell` and `RefCell`

Through an `Rc`, or any `*T`, a value can only be read. That is on purpose: a value that several parts of a program look at should not change unexpectedly. When it has to, its type says so. This is sometimes called *interior mutability*, because the value changes on the inside while everybody has a `*T` to it.

`core.Cell` holds a small value that can be read and replaced through any reference:

```slang run
import std.core;

struct Page { text: str; views: core.Cell![i64]; }

fun show(page: *Page) {
    page.views.set(page.views.get() + 1); // allowed, although `page` is a `*Page`
    println(page.text);
}

fun main() {
    const page = Page.{ text: "Welcome", views: core.Cell(0) };
    show(page.&);
    show(page.&);
    println(f"seen {page.views.get()} times");
}
```

```text output
Welcome
Welcome
seen 2 times
```

`show` takes a `*Page`, since to its callers it only shows the page. A `Cell` never lends what is in it. `get` gives a copy, so nobody can hold a reference to the old value, and nothing can go wrong while the program runs.

### Lending what is inside: `RefCell`

For values that are too large to copy each time there is `core.RefCell`. It lends the value, and checks the [rules for references](ownership.md#two-rules-for-references) while the program runs instead of before:

```slang run
import std.collections;
import std.core;

struct Diary { lines: core.RefCell![collections.Vec![String]]; }

fun write(diary: *Diary, line: str) {
    var lines = diary.lines.borrow_mut();
    lines.push(String(line));
} // `lines` ends here and gives the loan back

fun main() {
    const diary = Diary.{ lines: core.RefCell(collections.Vec![String]()) };
    write(diary.&, "Monday: rain");
    write(diary.&, "Tuesday: more rain");
    const lines = diary.lines.borrow();
    println(f"{lines.len()} lines, the last is '{lines[1]}'");
}
```

```text output
2 lines, the last is 'Tuesday: more rain'
```

`borrow` and `borrow_mut` return a **guard**, a value that stands for the loan. The loan lasts as long as the guard, usually until the end of the block. During that time there may be any number of guards from `borrow`, or a single one from `borrow_mut`. A program that breaks this rule stops:

```slang trap=RT0013
import std.core;

fun main() {
    const score = core.RefCell(0);
    const reader = score.borrow();
    var writer = score.borrow_mut(); // RT0013: `reader` still has the value
    writer.* += 1;
    println(reader.*);
}
```

> [!WARNING]
> The compiler does not see this mistake. It shows only when the program gets there, as [`RT0013`](../errors/RT0013.md). So keep the loans of a `RefCell` short, and do not call functions during one that may use the same cell.

A pair of braces is enough to end a loan early:

```slang run
import std.core;

fun main() {
    const score = core.RefCell(0);
    {
        const reader = score.borrow();
        println(f"before: {reader.*}");
    } // `reader` ends here
    {
        var writer = score.borrow_mut(); // nobody else has the value
        writer.* += 1;
    }
    println(f"after: {score.borrow().*}");
}
```

```text output
before: 0
after: 1
```

Cells and `Rc` fit together. A `core.Rc![core.RefCell![Game]]` is a game that several parts of a program own, and that each of them may change:

```slang run
import std.core;

struct Game { points: i64; }

fun win(game: *core.RefCell![Game]) { game.borrow_mut().points += 10; }

fun main() {
    const game = core.Rc(core.RefCell(Game.{ points: 0 }));
    const board = game.dup(); // the board shows the same game
    win(game.*.&);
    println(f"{board.borrow().points} points");
}
```

```text output
10 points
```

## Many values that end together: `region`

Reading a file, answering a request, drawing a picture: such work often makes hundreds of small values, and none of them is needed afterwards. Asking the system for memory hundreds of times, and giving it back piece by piece, is slow.

A **region** is a large piece of memory for such work. Values that are made in its block lie side by side in it, and at the end of the block the whole piece is given back at once:

```slang run
import std.collections;

fun main() {
    const summary = region {
        var words = collections.Vec![String](); // in the region, like all of its strings
        for word <- ["one", "small", "word", "after", "another"] { words.push(String(word)); }
        yield f"{words.len()} words, the last is {words[4]}"; // copied out of the region
    }; // the memory of the region is given back
    println(summary);
}
```

```text output
5 words, the last is another
```

Nothing about the `Vec` or the strings is different, and their destructors run as always. `yield` gives a value out of the block. It is copied to a place outside, because the region ends here. A reference into the region cannot leave it, and the compiler refuses an attempt with [`S0041`](../errors/S0041.md).

### Lending a region to a function

A function does not see the region of its caller, unless the call hands it over. For that, the region gets a name, and the call says `@(region: ...)`:

```slang run
import std.collections;

fun squares(n: i64) -> collections.Vec![i64] {
    var all = collections.Vec![i64](); // in the caller's region, if the call lends one
    for i <- 1..n + 1 { all.push(i * i); }
    return all;
}

fun main() {
    const sum = region work(cap: 4096) { // starts with room for 4096 bytes
        const all = squares@(region: work)(10);
        var sum = 0;
        for n <- all { sum += n; }
        yield sum;
    };
    println(sum);
}
```

```text output
385
```

Without the `@(region: work)`, `squares` would do the same with ordinary memory. So a function need not know about regions to be used with one.

### Values that lead to each other

In a region, values may even refer to each other in a circle, which neither `Owned` nor `Rc` can do well. `alloc` moves a value into the region and returns a `*T` that is good until the region ends:

```slang run
import std.core;

struct Guest { name: str; beside: core.Cell![Option![*Guest]]; }

fun guest(name: str) -> Guest {
    return Guest.{ name: name, beside: core.Cell![Option![*Guest]](Option.None) };
}

fun main() {
    region table {
        const ann = table.alloc(guest("Ann"));
        const bob = table.alloc(guest("Bob"));
        ann.beside.set(Option.Some(bob));
        bob.beside.set(Option.Some(ann)); // a circle: each leads to the other
        match ann.beside.get() {
            Some(neighbour) => { println(f"{ann.name} sits beside {neighbour.name}"); }
            None => { println(f"{ann.name} sits alone"); }
        }
    } // both guests end here, together with the region
}
```

```text output
Ann sits beside Bob
```

Nobody has to count anything. Both guests belong to the region, and the references between them are only references.

> [!TIP]
> Regions make a program faster, not more correct. Start without them, and measure before you add one: `slangc build --count=alloc,region,coro` makes a program that prints at its end how often it asked for memory. The chapter on structs shows [what it prints](structs_and_enums.md#how-much-memory-a-struct-takes).

How to use a region again for the next request, and what exactly happens to values that leave one, is described in [Memory and coroutines](../memory_and_coroutines.md#1-isolated-by-default-ownership--cache-local-block-arenas).

## What to use

| You have | Use |
| --- | --- |
| a type that contains itself | `core.Owned![T]`, or a `Vec![T]` |
| a value with several owners | `core.Rc![T]`; between coroutines `sync.Arc![T]` |
| a small value to change through a `*T` | `core.Cell![T]` |
| a large value to change through a `*T` | `core.RefCell![T]`; between coroutines `sync.Mutex![T]` |
| many values that end at the same time | a `region` block |
| values that lead to each other in circles | a `region` block, and `alloc` |

## Going on

- Several coroutines at a time: [Doing several things at once](coroutines.md).
- All methods of these types: [`std.core`](../library/packages.md#31-stdcore).
- The exact rules: [Ownership](../reference/control_flow_and_ownership.md#ownership--move).
