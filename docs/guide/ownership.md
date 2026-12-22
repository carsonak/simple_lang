# Ownership and references

Most values are copied when you use them: numbers, `bool`, `str`, and structs made of these. Some values hold something that must be given back, such as memory or an open file. These have one owner at a time, and the compiler keeps track of it. There is no garbage collector, and nothing to free by hand.

## One owner

```slang run
struct Guest {
    name: str;
    fun drop(self: *mut Self) { println(f"{self.name} leaves"); }
}

fun main() {
    const ann = Guest.{ name: "Ann" };
    {
        const bob = Guest.{ name: "Bob" };
        println(f"{ann.name} and {bob.name} are here");
    }
    println(f"only {ann.name} is here");
}
```

```text output
Ann and Bob are here
Bob leaves
only Ann is here
Ann leaves
```

`drop` is a destructor. It runs when the block of the owner ends, on every way out of it. `String`, `Vec`, and `File` have one too, so their memory or file is given back at a place you can point at.

## Giving a value away

`move` hands a value to a new owner. After that, the old name is empty:

```slang reject=S0012
import std.collections;

fun total(numbers: collections.Vec![i64]) -> i64 {
    var sum = 0;
    for n <- numbers[..] { sum += n; }
    return sum;
}

fun main() {
    var numbers = collections.Vec![i64]();
    numbers.push(4);
    println(f"{total(move numbers)}");
    println(f"{numbers.len()}");
}
```

`total` owned the vector and has destroyed it. Writing `total(numbers)` is an error as well (`S0023`), so that a value never goes away without a `move` in sight. `return` needs none: the function ends there anyway.

`total` only looks at the numbers, so it should not own them. It can borrow them.

## Borrowing

```slang run
import std.collections;

fun total(numbers: []i64) -> i64 {
    var sum = 0;
    for n <- numbers { sum += n; }
    return sum;
}

fun add_twice(numbers: *mut collections.Vec![i64], n: i64) {
    numbers.push(n);
    numbers.push(n);
}

fun main() {
    var numbers = collections.Vec![i64]();
    add_twice(numbers.&mut, 4);
    println(f"{total(numbers[..])} in {numbers.len()} numbers");
}
```

```text output
8 in 2 numbers
```

A reference lets a function use a value that it does not own:

| Type | Is | Made with |
| --- | --- | --- |
| `*T` | one value, to read | `x.&` |
| `*mut T` | one value, to change | `x.&mut` |
| `[]T`, `[]mut T` | some values in a row | `x[..]`, `x as []T` |
| `str` | text | `"..."`, `s[..]`, `s as str` |

Take a reference unless the function keeps the value. For text and lists, `str` and `[]T` fit the most callers.

## What can go wrong, and does not

In many languages a reference can point to something that is no longer there. Two rules prevent that.

**A reference does not outlive what it points to:**

```slang reject=S0041
fun greeting(name: str) -> str {
    const text = f"Hello {name}";
    return text[..];
}
```

`text` ends with the function. Return the `String` itself, and the caller owns it:

```slang
fun greeting(name: str) -> String { return f"Hello {name}"; }
```

**What it points to does not change while the reference is in use:**

```slang reject=S0042
import std.collections;

fun main() {
    var names = collections.Vec![String]();
    names.push(String("Ann"));
    const first = names[0][..];
    names.push(String("Bob"));
    println(first);
}
```

The second `push` may move all names to a larger piece of memory, and `first` would point to the old one. What counts is the last use: with `println(first)` before the second `push`, the program is fine. If you need `first` for longer, keep a copy: `String(first)`.

The same rule protects a loop from changes to what it goes through:

```slang reject=S0042
import std.collections;

fun main() {
    var numbers = collections.Vec![i64]();
    numbers.push(1);
    for n <- numbers[..] {
        if n > 0 { numbers.push(n - 1); }
    }
}
```

Collect the new numbers in a second vector, and add them after the loop.

## Functions that return references

The compiler checks each function on its own, and a caller sees only the first line. So a returned reference may point into any of the arguments that could hold it:

```slang reject=S0042
fun longer(a: str, b: str) -> str {
    return if a.len() > b.len() { yield a; } else { yield b; };
}

fun main() {
    var a = String("a long text");
    const b = String("short");
    const result = longer(a[..], b[..]);
    a.clear();
    println(result);
}
```

There is nothing to write for this, and no way to say that only `a` counts. If that gets in the way, return a copy or an index.

## Closures take things along

The brackets after `fun` say what a closure takes along from where it is written, and how:

```slang run
import std.core;

fun counter(start: i64) -> fun() -> i64 {
    const count = core.Cell(start);
    return fun[move count]() -> i64 {
        count.set(count.get() + 1);
        return count.get();
    };
}

fun main() {
    const next = counter(10);
    _ = next();
    println(f"{next()}");

    var total = 0;
    const add = fun[total.&mut](n: i64) { total.* += n; };
    add(3);
    add(4);
    println(f"{total}");
}
```

```text output
12
7
```

- `[x]` copies the value as it is now.
- `[move x]` takes it. The closure owns it, and it ends with the last copy of the closure.
- `[x.&]` and `[x.&mut]` borrow it. Inside, the name is the pointer, so it is used as `x.*`. Such a closure cannot outlive `x`.

All copies of a closure share what it took, so these names cannot be changed in it (`S0005`). A closure that remembers something, like `counter`, keeps it in a `Cell`.

## When one owner is not enough

| You have | Use |
| --- | --- |
| A value that is large, or a type that contains itself | `core.Owned![T]` |
| Several owners | `core.Rc![T]`, and `sync.Arc![T]` between coroutines |
| Something to change through a `*T` | `core.Cell![T]`, `core.RefCell![T]`, and `sync.Mutex![T]` between coroutines |
| Nodes that point at each other | a [region](../memory_and_coroutines.md), which ends them all at once |

Start with plain values and references, and turn to these when the compiler shows you that two parts of a program need the same value.

## Explicit copies with `Dup`

Values that own memory—like `String`, `Vec`, and structs holding them—are moved rather than copied by assignment. When you want an independent copy, call `.dup()` (from `core.Dup`):

- Structs, enums, tuples, arrays, and unions whose parts all fit `Dup` get `.dup()` automatically unless they define `drop`, are marked `@[cell]`, or opt out with `@[no_dup]`.
- `Rc` and `Arc` also use `.dup()` to share another handle to the same value.
- `.dup()` allocates in the caller's active `region` when the type uses one.

The exact rules are in the [specification](../reference/control_flow_and_ownership.md#references-t-mut-t-t-str).
