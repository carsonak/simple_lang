# Sharing and memory

One owner for each value, and references for everybody else: with these rules from the [last chapter](ownership.md) you can write most programs. This chapter is about the rest. We look at values that contain others of their own kind, values with several owners, and many small values that end together.

You need none of this for a first program. Come back when the compiler, or a design, asks for it.

## A type that contains itself

A family tree is made of people, and each of them has a mother, who is a person too. Written down like that, it does not work:

```slang reject=S0021
struct Person {
    name: str;
    mother: Option![Person];
}
```

A struct lies in one piece of memory, with all its fields in it. A `Person` in a `Person` in a `Person` would never end, so the compiler asks how large it should be ([`S0021`](../errors/S0021.md)).

`core.Owned` puts a value somewhere else in memory, and keeps only its address. An address always has the same size:

```slang run
import std.core;

struct Person {
    name: str;
    mother: Option![core.Owned![Person]];
}

fun main() {
    const eve = Person.{ name: "Eve", mother: Option.None };
    const ann = Person.{ name: "Ann", mother: Option.Some(core.Owned(move eve)) };
    match ann.mother {
        Option.Some(mother) => println(f"{ann.name} is the daughter of {mother.name}"),
        Option.None => println(f"nobody knows the mother of {ann.name}"),
    };
}
```

```text output
Ann is the daughter of Eve
```

`Owned` is still one owner: Eve belongs to Ann's field, and ends with it. A collection does the same job. `children: collections.Vec![Person]` needs no `Owned`, because a `Vec` keeps its elements elsewhere anyway.

## Several owners

Sometimes nobody can say which part of a program will need a value the longest. Two readers of the same book, for example, and whoever finishes last puts it away. `core.Rc` lets a value have several owners. It counts them, and the value ends with the last one:

```slang run
import std.core;

struct Book {
    title: String;
    fun drop(self: *mut Self) { println(f"{self.title} goes back to the shelf"); }
}

struct Reader { name: str; book: core.Rc![Book]; }

fun main() {
    const book = core.Rc(Book.{ title: String("Atlas") });
    const ann = Reader.{ name: "Ann", book: book.dup() };
    {
        const bob = Reader.{ name: "Bob", book: move book };
        println(f"{ann.name} and {bob.name} read {bob.book.title}");
    }
    println(f"{ann.name} still reads {ann.book.title}");
}
```

```text output
Ann and Bob read Atlas
Ann still reads Atlas
Atlas goes back to the shelf
```

`book.dup()` does not copy the book. It makes one more owner of the same one, which costs as much as adding one to a number.

Use `Rc` when there really are several owners, and not to get around a message of the compiler. A program in which everything belongs to everybody is hard to follow. Between coroutines, take `sync.Arc` from [`std.sync`](../library/packages.md#34-stdsync) instead, whose count is safe there.

## Changing something that is shared

Through an `Rc`, or any `*T`, a value can only be read. That is on purpose: a value that several parts of a program look at should not change under their eyes. When it has to, it says so in its type.

`core.Cell` holds a small value that can be read and replaced through any reference:

```slang run
import std.core;

struct Page { text: str; views: core.Cell![i64]; }

fun show(page: *Page) {
    page.views.set(page.views.get() + 1);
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

`show` takes a `*Page`, since to its callers it only shows the page. A `Cell` never lends what is in it. You get a copy with `get`, so nobody can hold a reference to the old value.

For values that are too large to copy each time there is `core.RefCell`. It lends the value, and checks the rules for references while the program runs:

```slang run
import std.collections;
import std.core;

struct Diary { lines: core.RefCell![collections.Vec![String]]; }

fun write(diary: *Diary, line: str) {
    var lines = diary.lines.borrow_mut();
    lines.push(String(line));
}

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

`borrow` and `borrow_mut` lend the value until the end of the block. Either one may change it, or any number may read it. When the program breaks that rule, it stops with [`RT0013`](../errors/RT0013.md), so keep these blocks short.

## Many values that end together

Reading a file, answering a request, drawing a picture: such work often makes hundreds of small values, and none of them is needed afterwards. Asking the system for memory hundreds of times, and giving it back piece by piece, is slow.

A **region** is a large piece of memory for such work. Values that are made in its block lie side by side in it, and at the end of the block it is given back at once:

```slang run
import std.collections;

fun main() {
    const summary = region {
        var words = collections.Vec![String]();
        for word <- ["one", "small", "word", "after", "another"] { words.push(String(word)); }
        yield f"{words.len()} words, the last is {words[4]}";
    };
    println(summary);
}
```

```text output
5 words, the last is another
```

Nothing about the `Vec` or the strings is different, and their destructors run as always. `yield` gives a value out of the block. It is copied to a place outside, because the region ends here. A reference into the region cannot leave it, and the compiler watches over that too.

A function does not see the region of its caller, unless you hand it over. How to do that, how to use a region again for the next request, and what happens to values that leave it, is described in [Memory and coroutines](../memory_and_coroutines.md#1-isolated-by-default-ownership--cache-local-block-arenas).

Regions make a program faster, not more correct. Start without them, and [measure](structs_and_enums.md#how-much-memory-a-struct-takes) before you add one.

## What to use

| You have | Use |
| --- | --- |
| a type that contains itself | `core.Owned![T]`, or a `Vec![T]` |
| a value with several owners | `core.Rc![T]`; between coroutines `sync.Arc![T]` |
| a small value to change through a `*T` | `core.Cell![T]` |
| a large value to change through a `*T` | `core.RefCell![T]`; between coroutines `sync.Mutex![T]` |
| many values that end at the same time | a `region` block |

They fit together. `core.Rc![core.RefCell![Game]]` is a game that several parts of a program own, and that each of them may change.

## Going on

- Several coroutines at a time: [Doing several things at once](coroutines.md).
- All methods of these types: [Core package](../library/packages.md).
- The exact rules: [Ownership](../reference/control_flow_and_ownership.md#ownership--move).
