# Ownership and references

A book belongs to somebody. You can give it away, and then you no longer have it. You can lend it, and get it back. You cannot throw it away while a friend is reading it.

simple_lang treats values like such books. Once you have these three ideas, *owning*, *giving* and *lending*, most of the messages about ownership explain themselves. This chapter goes through them one at a time, and names the words that the compiler uses for them.

## At a glance

- Every value has one **owner**: the variable, field or element that it is in. When the owner's block ends, the value is destroyed, and its **destructor** `drop` runs.
- `move` **gives** a value to a new owner. The old name is empty afterwards.
- A **reference**, such as `*T`, `[]T` or `str`, **lends** a value. The owner keeps it.
- While a value is lent, it can neither end nor change. The compiler checks this before the program runs.

## Values that are copied: `Copy`

With small values there is nothing to think about. Using a number copies it:

```slang run
fun main() {
    const pages = 120;
    var left = pages; // a second number, with the same value
    left -= 20;
    println(f"{left} of {pages} pages left");
}
```

```text output
100 of 120 pages left
```

`left` and `pages` are two numbers, and changing one does not touch the other. The same goes for `bool` and `char`, for references such as `str`, and for arrays, structs, tuples and enums that are made only of such values. In a generic function, the bound `T: Copy` asks for a type of this kind.

There is one exception. A struct with a destructor of its own is never copied, even if its only field is a number. The next section shows why.

## Owned values and destructors: `drop`

Some values hold something that has to be given back when it is no longer needed. A `String` and a `Vec` hold memory, a `File` holds an open file. Such a value has exactly one owner, and when the block of the owner ends, so does the value. We can watch that happen with a type that says something at its end:

```slang run
struct Book {
    title: str;
    fun drop(self: *mut Self) { println(f"goodbye, {self.title}"); }
}

fun main() {
    const _atlas = Book.{ title: "Atlas" };
    {
        const _novel = Book.{ title: "Novel" };
        println("reading");
    } // `_novel` ends here, and its `drop` runs
    println("done");
} // `_atlas` ends here
```

```text output
reading
goodbye, Novel
done
goodbye, Atlas
```

> [!NOTE]
> The names `_atlas` and `_novel` start with `_` because nothing reads them. Without it, the compiler would point out an unused variable ([`W0001`](../errors/W0001.md)).

`drop` is a **destructor**. It runs when the block of the owner ends, whether that happens at the closing brace, by a `return`, or because `?` passes an error on. Values of the same block end in reverse order, the newest first, so a value can rely on the older ones until its own end. If there were two copies of one `Book`, its `drop` would run twice, for a single book: that is why such a type is not copied.

Your own types seldom need a `drop`. `String`, `Vec` and `File` have one, and a struct with such fields ends them by itself. That is why nothing in simple_lang has to be freed by hand, and why there is no garbage collector: the end of a value is a place in the program that you can point at.

> [!TIP]
> You never call the method yourself: `atlas.drop()` is an error ([`S0026`](../errors/S0026.md)), because the value would then end a second time with its block. To end a value early, write `drop(move atlas);`.

## Giving a value away: `move`

`move` gives a value to a new owner:

```slang run
fun wrap(gift: String) -> String { return f"[{gift}]"; } // `gift` ends here

fun main() {
    const book = String("Atlas");
    const parcel = wrap(move book); // from here on, `book` is empty
    println(parcel);
}
```

```text output
[Atlas]
```

The text itself stays where it is in memory. Only who is responsible for it changes, so giving away a long text is as quick as giving away a short one:

![Before the call, book owns the text. After wrap(move book), gift owns the same text and book is empty.](../images/move.svg)

Using the empty name again is a mistake that the compiler finds:

```slang reject=S0012
fun wrap(gift: String) -> String { return f"[{gift}]"; }

fun main() {
    const book = String("Atlas");
    const parcel = wrap(move book);
    println(parcel);
    println(book); // S0012: `book` was given away two lines above
}
```

Whoever owns a value last also ends it. Here that is the function `read`, not `main`:

```slang run
struct Book {
    title: str;
    fun drop(self: *mut Self) { println(f"goodbye, {self.title}"); }
}

fun read(book: Book) {
    println(f"reading {book.title}");
} // the new owner ends here, and the book with it

fun main() {
    const atlas = Book.{ title: "Atlas" };
    read(move atlas);
    println("back in main");
}
```

```text output
reading Atlas
goodbye, Atlas
back in main
```

`return` needs no `move`. It gives the value to the caller by itself, since the function ends there anyway.

> [!TIP]
> **Try it:** write `wrap(book)` without `move`. The compiler refuses that as well ([`S0023`](../errors/S0023.md)), so that a value never disappears without a word in the program that says so.

## Lending a value: `*T`, `[]T` and `str`

Giving a book away just so that somebody can count its pages would be silly. Most functions only want to look at a value, so we lend it to them:

```slang run
import std.collections;

fun longest(titles: []String) -> usize {
    var most: usize = 0;
    for title <- titles {
        if title.len() > most { most = title.len(); }
    }
    return most;
}

fun main() {
    var titles = collections.Vec![String]();
    titles.push(String("Atlas"));
    titles.push(String("Cooking"));
    const most = longest(titles[..]); // lent for the time of the call
    println(f"the longest of {titles.len()} titles has {most} letters");
}
```

```text output
the longest of 2 titles has 7 letters
```

`titles[..]` makes a **reference**: it says where the titles are, without owning them. After the call, `titles` is as usable as before. There are references for one value, for several in a row, and for text:

| Type | Lends | Made with |
| --- | --- | --- |
| `*T` | one value, to read | `x.&` |
| `*mut T` | one value, to change | `x.&mut` |
| `[]T`, `[]mut T` | values in a row, to read or to change | `x[..]` |
| `str` | text, to read | `"..."`, or `s[..]` of a `String` |

You have seen `*T` and `*mut T` before: the chapter on [functions](functions.md#changing-something-of-the-caller-mut-t) calls them *pointers*. They are the same types. "Pointer" says what they hold, an address, and "reference" says what they mean for ownership: whoever has one borrows.

A reference with `mut` may change what it leads to:

```slang run
import std.collections;

fun add_twice(titles: *mut collections.Vec![String], title: str) {
    titles.push(String(title));
    titles.push(String(title));
}

fun main() {
    var titles = collections.Vec![String]();
    add_twice(titles.&mut, "Atlas"); // `.&mut` says: `titles` may be different afterwards
    println(titles.len());
}
```

```text output
2
```

### Which one should a function take?

- It only **looks** at the value: take a reference, `str` for text and `[]T` for a list. They fit the most callers.
- It **changes** the value: take `*mut T`.
- It **keeps** the value, for example in a field: take the value itself, `T`. The caller gives it with `move`.

## Two rules for references

In many languages a reference can lead to something that is no longer there. The program then reads whatever has taken its place, and nobody can say what happens next. simple_lang prevents this with two rules, which are checked before the program runs.

### A reference ends before its target: `S0041`

You cannot keep reading a book whose owner has thrown it away:

```slang reject=S0041
fun label(title: str) -> str {
    const text = f"Book: {title}";
    return text[..]; // S0041: `text` ends with this function
}
```

`text` belongs to `label` and ends with it, so the reference would lead nowhere ([`S0041`](../errors/S0041.md)). Give the caller the text itself instead of a reference to it:

```slang run
fun label(title: str) -> String {
    return f"Book: {title}"; // the caller is the new owner
}

fun main() { println(label("Atlas")); }
```

```text output
Book: Atlas
```

### What is lent does not change: `S0042`

Nobody may swap the pages while you read. Here `first` leads to a title in the list, and the list changes before `first` is last used:

```slang reject=S0042
import std.collections;

fun main() {
    var titles = collections.Vec![String]();
    titles.push(String("Atlas"));
    const first = titles[0].&;      // lends the first title
    titles.push(String("Cooking")); // S0042: this may move the titles
    println(first.*);
}
```

Why should adding a title harm the first one? A `Vec` keeps its elements side by side in one piece of memory. When that is full, `push` takes a larger piece, moves all elements there, and gives the old one back. `first` would still lead to the old place ([`S0042`](../errors/S0042.md)):

![Before the push, titles and first lead to the same memory. The push moves the titles to larger memory, and first would lead to memory that was given back.](../images/vec_grows.svg)

There are two ways out. Use the reference earlier, since what counts is where a reference is last used, not where its block ends. Or keep a copy, which does not depend on the list at all:

```slang run
import std.collections;

fun main() {
    var titles = collections.Vec![String]();
    titles.push(String("Atlas"));

    const first = titles[0].&;
    println(first.*);               // last use of `first`
    titles.push(String("Cooking")); // so this is fine

    const kept = titles[0].dup();   // a `String` of its own
    titles.clear();
    println(f"{kept}, from a list with {titles.len()} titles");
}
```

```text output
Atlas
Atlas, from a list with 0 titles
```

The rule also protects a loop from changes to what it goes through:

```slang reject=S0042
import std.collections;

fun main() {
    var numbers = collections.Vec.from([3, 0, 5]);
    for n <- numbers {                       // the loop has borrowed `numbers`
        if n > 0 { numbers.push(n - 1); }    // S0042
    }
}
```

Collect the new numbers in a second `Vec`, and add them after the loop:

```slang run
import std.collections;

fun main() {
    var numbers = collections.Vec.from([3, 0, 5]);
    var smaller = collections.Vec![i64]();
    for n <- numbers {
        if n > 0 { smaller.push(n - 1); }
    } // the loop gives `numbers` back
    for n <- smaller { numbers.push(n); }
    println(f"{numbers.len()} numbers");
}
```

```text output
5 numbers
```

> [!NOTE]
> At any time, a value has either any number of readers, `*T`, or a single writer, `*mut T`. A call such as `f(x.&mut, x.&)` is therefore refused with `S0042` too: `f` could change `x` through one while it reads through the other.

## Making a copy: `dup` and `Dup`

A copy of a large list takes time and memory, so simple_lang never makes one behind your back. You ask for it with `dup`:

```slang run
import std.collections;

fun main() {
    var mine = collections.Vec.from([1]);
    var yours = mine.dup(); // new memory, with the same numbers
    yours.push(2);
    println(f"{mine.len()} and {yours.len()}");
}
```

```text output
1 and 2
```

`dup` is the one method of the [interface](structs_and_enums.md#interfaces) `core.Dup`. Your own structs, enums and tuples fit it without a word, as long as all their parts do:

```slang run
struct Book { title: String; pages: i64; }

fun main() {
    const atlas = Book.{ title: String("Atlas"), pages: 120 };
    var second = atlas.dup(); // copies the title and the number
    second.title.push_str(", second copy");
    println(f"{atlas.title} / {second.title}");
}
```

```text output
Atlas / Atlas, second copy
```

A type with a `drop` of its own has no `dup`, because only its author knows what a copy of it would mean. The author can say so with a `fits core.Dup for Book { ... }` block.

So there are two kinds of copies. A type that fits `Copy` is copied by every use, because that only takes a few bytes. A type that fits `Dup` is copied where you write `dup()`, because that may take memory. Every `Copy` type has a `dup` as well, which generic code relies on.

## Functions that return a reference

The compiler looks at one function at a time. At a call it sees only the first line of the function, not what happens inside:

```slang reject=S0042
fun longer(a: str, b: str) -> str {
    return if a.len() > b.len() { yield a; } else { yield b; };
}

fun main() {
    var atlas = String("The large atlas");
    const novel = String("A novel");
    const title = longer(atlas[..], novel[..]); // may lead into either of them
    atlas.clear();                              // S0042: `title` is still needed below
    println(title);
}
```

The first line of `longer` does not say which of the two texts the result comes from, so both count as lent until `title` is last used. There is nothing to write for this. If it gets in your way, let the function return a `String`, or an index, which borrows nothing.

## Closures: capturing variables

A function that is written inside of another one can use the variables around it. Such a function is a **closure**, and what it takes along are its **captures**. The brackets after `fun` list them, and say how each one is taken:

```slang run
fun main() {
    var total = 0;
    const add = fun[total.&mut](pages: i64) { total.* += pages; };
    add(120);
    add(80); // last use of `add`, which had borrowed `total`
    println(f"{total} pages");
}
```

```text output
200 pages
```

The words are the ones you know by now:

- `[x]` takes a copy of the value as it is now. For a value that has an owner, such as a `String`, it is an error.
- `[move x]` takes the value itself. It ends together with the closure.
- `[x.&]` and `[x.&mut]` borrow it. Inside, `x` is the reference, so its value is `x.*`. Such a closure cannot outlive `x`.

Variables that a closure copied or moved cannot be modified inside it. If they could, it would be easy to believe that this changes the variable outside:

```slang reject=S0005
fun main() {
    var total = 0;
    const add = fun[total](pages: i64) {
        total += pages; // S0005: this `total` is a copy
    };
    add(120);
}
```

A closure that remembers something from one call to the next keeps it in a [`Cell`](memory.md#changing-what-is-shared-cell-and-refcell).

## What to use

| You want to | Write |
| --- | --- |
| let a function look at a value | `f(x.&)`, `f(text[..])`, `f(list[..])` |
| let a function change a value | `f(x.&mut)` |
| give a value to somebody | `f(move x)` |
| have a second one | `x.dup()` |
| end a value before its block does | `drop(move x)` |

When the compiler complains, ask who should own the value. Often the answer is that the function wanted to look, and took the value instead.

## Going on

- Several owners, types that contain themselves, and memory for many small values: [Sharing and memory](memory.md).
- Two coroutines and one value: [Doing several things at once](coroutines.md#two-tasks-one-variable-s0043).
- The exact rules: [Ownership](../reference/control_flow_and_ownership.md#ownership--move) and [references](../reference/control_flow_and_ownership.md#references-t-mut-t-t-str).
