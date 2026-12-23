# Ownership and references

A book belongs to somebody. You can give it away, and then you no longer have it. You can lend it, and get it back. You cannot throw it away while a friend is reading it.

simple_lang treats values like such books. Once you have these three ideas, *owning*, *giving* and *lending*, most of the messages about ownership explain themselves. In this chapter we go through them one at a time.

## Values that are copied

With small values there is nothing to think about. Using a number copies it:

```slang run
fun main() {
    const pages = 120;
    var left = pages;
    left -= 20;
    println(f"{left} of {pages} pages left");
}
```

```text output
100 of 120 pages left
```

`left` and `pages` are two numbers, and changing one does not touch the other. The same goes for `bool`, `char`, and structs that are made of such values.

## Values that belong to somebody

Some values hold something that has to be given back when it is no longer needed. A `String` and a `Vec` hold memory, a `File` holds an open file. Such a value has exactly one **owner**: the variable, field or element that it is in.

When the block of the owner ends, so does the value. We can watch that happen with a type that says something at its end:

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
    }
    println("done");
}
```

```text output
reading
goodbye, Novel
done
goodbye, Atlas
```

`drop` is a **destructor**. You never call it. It runs when the block of the owner ends, whether the block is left at its end, by a `return`, or because of an error. (The names start with `_` because nothing reads them, and the compiler would ask about that.)

Your own types seldom need a `drop`. `String`, `Vec` and `File` have one, and a struct with such fields ends them by itself. That is why nothing in simple_lang has to be freed by hand, and why there is no garbage collector: the end of a value is a place that you can point at.

## Giving a value away

`move` gives a value to a new owner:

```slang run
fun wrap(gift: String) -> String { return f"[{gift}]"; }

fun main() {
    const book = String("Atlas");
    const parcel = wrap(move book);
    println(parcel);
}
```

```text output
[Atlas]
```

The function `wrap` now owns the text, and the name `book` is empty. Using it again is a mistake that the compiler finds:

```slang reject=S0012
fun wrap(gift: String) -> String { return f"[{gift}]"; }

fun main() {
    const book = String("Atlas");
    const parcel = wrap(move book);
    println(parcel);
    println(book);
}
```

**Try it:** write `wrap(book)` without `move`. The compiler refuses that as well ([`S0023`](../errors/S0023.md)), so that a value never disappears without a word in the program that says so.

`return` is the exception. It gives the value to the caller without a `move`, since the function ends there anyway.

## Lending a value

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
    println(f"the longest of {titles.len()} titles has {longest(titles[..])} letters");
}
```

```text output
the longest of 2 titles has 7 letters
```

`titles[..]` makes a **reference**: it says where the titles are, without owning them. After the call, `titles` is as usable as before.

There are references for one value, for several in a row, and for text:

| Type | Lends | Made with |
| --- | --- | --- |
| `*T` | one value, to read | `x.&` |
| `*mut T` | one value, to change | `x.&mut` |
| `[]T`, `[]mut T` | values in a row, to read or to change | `x[..]` |
| `str` | text, to read | `"..."`, or `s[..]` of a `String` |

A reference with `mut` may change what it leads to:

```slang run
import std.collections;

fun add_twice(titles: *mut collections.Vec![String], title: str) {
    titles.push(String(title));
    titles.push(String(title));
}

fun main() {
    var titles = collections.Vec![String]();
    add_twice(titles.&mut, "Atlas");
    println(titles.len());
}
```

```text output
2
```

The `.&mut` is written at the call, so a reader sees there that `titles` may be different afterwards.

### Which one should a function take?

- It only **looks** at the value: take a reference, `str` for text and `[]T` for a list. They fit the most callers.
- It **changes** the value: take `*mut T`.
- It **keeps** the value, for example in a field: take the value itself, `T`. The caller gives it with `move`.

## Two rules for what is lent

In many languages a reference can lead to something that is no longer there. The program then reads whatever has taken its place, and nobody can say what happens next. simple_lang prevents this with two rules, which are checked before the program runs.

### A reference ends before what it leads to

You cannot keep reading a book whose owner has thrown it away:

```slang reject=S0041
fun label(title: str) -> str {
    const text = f"Book: {title}";
    return text[..];
}
```

`text` belongs to `label` and ends with it, so the reference would lead nowhere ([`S0041`](../errors/S0041.md)). Give the caller the text itself instead:

```slang
fun label(title: str) -> String { return f"Book: {title}"; }
```

### What is lent does not change

Nobody may swap the pages while you read. Here `first` leads to a title in the list, and the list changes before `first` was used for the last time:

```slang reject=S0042
import std.collections;

fun main() {
    var titles = collections.Vec![String]();
    titles.push(String("Atlas"));
    const first = titles[0][..];
    titles.push(String("Cooking"));
    println(first);
}
```

Why should adding a title harm the first one? A `Vec` keeps its elements in one piece of memory. When that is full, `push` moves them all to a larger one, and `first` would still lead to the old place ([`S0042`](../errors/S0042.md)).

There are two ways out:

- Use the reference earlier. With `println(first)` in front of the second `push`, the program is fine: what counts is where a reference is used last, not where its block ends.
- Keep a copy: `const first = String(titles[0][..]);`.

The rule also protects a loop from changes to what it goes through:

```slang reject=S0042
import std.collections;

fun main() {
    var numbers = collections.Vec![i64]();
    numbers.push(3);
    for n <- numbers[..] {
        if n > 0 { numbers.push(n - 1); }
    }
}
```

Collect the new numbers in a second `Vec`, and add them after the loop.

## Making a copy

A copy of a large list takes time and memory, so simple_lang never makes one behind your back. You ask for it with `dup`:

```slang run
import std.collections;

fun main() {
    var mine = collections.Vec![i64]();
    mine.push(1);
    var yours = mine.dup();
    yours.push(2);
    println(f"{mine.len()} and {yours.len()}");
}
```

```text output
1 and 2
```

Your own structs, enums and tuples have `dup` too, as long as all their parts do. A type with a `drop` of its own has none, because only its author knows what a copy of it would mean.

## Functions that return a reference

The compiler looks at one function at a time. At a call it sees only the first line of the function, not what happens inside:

```slang reject=S0042
fun longer(a: str, b: str) -> str {
    return if a.len() > b.len() { yield a; } else { yield b; };
}

fun main() {
    var atlas = String("The large atlas");
    const novel = String("A novel");
    const title = longer(atlas[..], novel[..]);
    atlas.clear();
    println(title);
}
```

`title` may lead into `atlas` or into `novel`. The first line of `longer` does not say which, so both count as lent until `title` was used for the last time. There is nothing to write for this. If it gets in your way, return a `String`, or an index.

## Functions that take something along

A function written inside of another one can use the variables around it. The brackets after `fun` say which, and how:

```slang run
fun main() {
    var total = 0;
    const add = fun[total.&mut](pages: i64) { total.* += pages; };
    add(120);
    add(80);
    println(f"{total} pages");
}
```

```text output
200 pages
```

The words are the ones you know by now:

- `[x]` takes a copy of the value as it is now.
- `[move x]` takes the value itself. It ends together with the function value.
- `[x.&]` and `[x.&mut]` borrow it. Inside, `x` is the reference, so its value is `x.*`. Such a function cannot outlive `x`.

What a function value has copied or taken cannot be changed inside of it ([`S0005`](../errors/S0005.md)). One that remembers something from call to call keeps it in a [`Cell`](memory.md#changing-something-that-is-shared).

## What to use

| You want to | Write |
| --- | --- |
| let a function look at a value | `f(x.&)`, `f(text[..])`, `f(list[..])` |
| let a function change a value | `f(x.&mut)` |
| give a value to somebody | `f(move x)` |
| have a second one | `x.dup()` |

When the compiler complains, ask who should own the value. Often the answer is that the function wanted to look, and took the value instead.

## Going on

- Several owners, types that contain themselves, and memory for many small values: [Sharing and memory](memory.md).
- Two coroutines and one value: [Doing several things at once](coroutines.md#two-tasks-one-variable).
- The exact rules: [Ownership](../reference/control_flow_and_ownership.md#references-t-mut-t-t-str).
