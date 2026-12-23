# Collections

A keeper's morning begins with paper. There is a list of cages to clean, a table with the food for each animal, a line of visitors at the gate, a note of who already had breakfast, and a pile of problems with the worst one on top. All of these hold many things, but each one answers a different question.

An [array](values_and_types.md#many-values-of-one-type-arrays-and-slices) has a fixed length. The types in this chapter grow and shrink while the program runs. They are in the module `std.collections`, and choosing the right one often makes a program both shorter and faster.

## At a glance

| Type | Holds | Its question |
| --- | --- | --- |
| `Vec![T]` | a list in order | What is at position 3? |
| `HashMap![K, V]` | values, each under a key | What belongs to "seals"? |
| `HashSet![T]` | things, each only once | Is this one in it? |
| `Deque![T]` | a line with two ends | Who is next? |
| `BinaryHeap![T]` | a pile, the greatest on top | Which one is the most important? |

Each starts empty with `Type()`, or with the elements of a list with `Type.from([...])`.

## A list that grows: `Vec`

```slang run
import std.collections;

fun main() {
    var cages = collections.Vec.from(["seals", "owls"]);
    cages.push("bears");                     // at the end
    cages[1] = "penguins";                   // change one
    println(f"{cages.len()} cages, first the {cages[0]}");
    println(f"{cages[..]}");                 // all elements, as a slice

    match cages.pop() {                      // takes the last one out
        Some(cage) => { println(f"the {cage} are clean"); }
        None => { println("nothing to do"); }
    }
    for cage <- cages { println(f"left: {cage}"); }
}
```

```text output
3 cages, first the seals
["seals", "penguins", "bears"]
the bears are clean
left: seals
left: penguins
```

A `Vec` is what you want most of the time. Its elements lie side by side, so reading one by its position is as fast as in an array. `pop` gives an `Option`, since the list may be empty.

Positions work as in an array too, and one that does not exist stops the program. When you are not sure, ask with `get`, which gives an `Option` instead, or with `get_or`, which has a replacement:

```slang run
import std.collections;

fun main() {
    const cages = collections.Vec.from(["seals", "owls"]);
    println(cages.get(7).is_none());
    println(cages.get_or(7, "no such cage"));
}
```

```text output
true
no such cage
```

> [!NOTE]
> The compiler finds the type of the elements from the list. All of them have one type, and you can write it if you want another than the usual: `Vec![u8].from([1, 2])`. An empty list says nothing about its elements, so a `Vec` that starts empty needs the type: `collections.Vec![str]()`.

### Sorting: `sort` and `sort_by`

```slang run
import std.collections;

fun main() {
    var weights = collections.Vec.from([310, 4, 95]);
    collections.sort(weights[..]);
    println(f"{weights[..]}");

    var names = ["Bo", "Rosie", "Sam"];
    collections.sort_by_key(names[..], fun(name: *str) -> i64 { return -(name.len() as i64); });
    println(f"{names}"); // the longest first
}
```

```text output
[4, 95, 310]
["Rosie", "Sam", "Bo"]
```

`sort` works on a slice, so it can sort an array, a `Vec`, or a part of one. It takes everything that has an order, which the chapter on [operators](operators.md#less-and-greater-deriveord) explains. `sort_by_key` sorts by something that a function computes for each element, and `sort_by` by a function that compares two of them.

## Looking things up: `HashMap`

A table has a **key** on the left and a value on the right. To find the food for the seals, nobody reads the table from the top, and a `HashMap` does not either. It goes straight to the entry, however many there are:

```slang run
import std.collections;

fun main() {
    var food = collections.HashMap.from([("seals", 40), ("owls", 2)]); // kilograms
    _ = food.insert("bears", 25);         // a new entry
    food["seals"] += 5;                   // changes one that is there
    println(food["seals"]);

    match food.get("lions") {             // when you are not sure
        Some(kilos) => { println(f"{kilos.*} kg"); }
        None => { println("we have no lions"); }
    }
    println(f"{food.get_or("lions", 0)} {food.contains("owls")} {food.len()}");
}
```

```text output
45
we have no lions
0 true 3
```

`food["lions"]` would stop the program with [`RT0019`](../errors/RT0019.md), and so would `food["lions"] = 30`. Brackets only reach entries that exist, so a misspelled key never creates a second entry without anybody noticing. New entries come from `insert`. It gives back the old value of the key as an `Option`, and `_ =` says that you do not need it.

Counting is a common use. Each letter is a key, and its value is how often it was there:

```slang run
import std.collections;

fun main() {
    var count = collections.HashMap![char, i64]();
    for letter <- "banana" {
        match count.get_mut(letter) {
            Some(n) => { n.* += 1; }               // `n` leads to the value in the map
            None => { _ = count.insert(letter, 1); }
        }
    }
    println(f"a: {count['a']}, n: {count['n']}");
    for letter, n <- count {
        if n == 1 { println(f"only once: {letter}"); }
    }
}
```

```text output
a: 3, n: 2
only once: b
```

A loop over a map gives the key and the value of each entry. The order of the entries differs from one run of the program to the next, on purpose, so that no program comes to depend on it. If you need an order, put the keys into a `Vec` and sort them.

## Being in or not: `HashSet`

Sometimes the key is all there is. A `HashSet` knows which things are in it, each of them once:

```slang run
import std.collections;

fun main() {
    var fed = collections.HashSet![str]();
    for name <- ["Sam", "Rosie", "Sam"] {
        if fed.insert(name) { // `false` if it was already in the set
            println(f"breakfast for {name}");
        } else {
            println(f"{name}, you had yours!");
        }
    }
    println(f"{fed.len()} fed, Bo among them: {fed.contains("Bo")}");
}
```

```text output
breakfast for Sam
breakfast for Rosie
Sam, you had yours!
2 fed, Bo among them: false
```

You could search a `Vec` instead. For ten names that is fine, but with ten thousand it reads them all, again and again, while a `HashSet` finds the answer at once.

## A line of people: `Deque`

At the gate, people join at the back and leave at the front. Taking the first element out of a `Vec` would mean moving all others up by one. A `Deque`, a *double-ended queue*, is quick at both ends:

```slang run
import std.collections;

fun main() {
    var gate = collections.Deque.from(["Ada", "Bo"]);
    gate.push_back("Cy");
    gate.push_front("a doctor"); // may go first
    for {
        match gate.pop_front() {
            Some(name) => { println(f"welcome, {name}"); }
            None => { break; } // nobody is left
        }
    }
}
```

```text output
welcome, a doctor
welcome, Ada
welcome, Bo
welcome, Cy
```

## The most important first: `BinaryHeap`

A keeper does not work through problems in the order in which they came in. The escaped bear is first. `pop` of a `BinaryHeap` always takes the greatest element, however they were added:

```slang run
import std.collections;

fun main() {
    var problems = collections.BinaryHeap![(i64, str)](); // how bad, and what
    problems.push((2, "a flickering lamp"));
    problems.push((9, "an escaped bear"));
    problems.push((5, "a blocked drain"));
    for problems.len() > 0 {
        match problems.pop() {
            Some(problem) => { println(f"{problem.0}: {problem.1}"); }
            None => {}
        }
    }
}
```

```text output
9: an escaped bear
5: a blocked drain
2: a flickering lamp
```

Tuples are compared part by part, so the number in front decides. If you only need everything in order once, put it into a `Vec` and sort it. A heap is for work that keeps coming in while you take out the most urgent.

## Who owns the elements

What is in a collection belongs to it. For numbers and for `str` this makes no difference, since they are [copied](ownership.md#values-that-are-copied-copy) anyway. A `String` has memory of its own and exactly one owner, so it has to be handed over with `move`, and the variable is empty afterwards:

```slang run
import std.collections;

fun main() {
    var names = collections.Vec![String]();
    const baby = String("Momo");
    names.push(move baby);         // `names` owns the text now
    names.push(String("Rosie"));   // a new value needs no `move`

    for name <- names { println(name); } // the loop only borrows each name

    var long = collections.Vec![String]();
    for name <- move names {       // this one takes the list apart
        if name.len() > 4 { long.push(move name); }
    } // names that were not moved on are destroyed
    println(f"{long[..]}");
}
```

```text output
Momo
Rosie
["Rosie"]
```

`push` and `insert` take a value over, `pop` and `remove` give one back, and `get` and `[]` only lend it. An ordinary loop lends the elements too. With `for name <- move names`, each round owns its element, and `names` is gone afterwards. The chapter on [ownership](ownership.md) explains these words from the beginning.

## Room: `cap`

A `Vec` asks for more memory now and then as it grows, and moves its elements there. If you know how many will come, you can ask for the room at once with `Vec![T](cap: 100)`. All collections take `cap`, and it always counts elements. It never limits anything, it only saves some of the moving.

Inside of a [`region`](memory.md#many-values-that-end-together-region) block, collections take their memory from that region. The program looks the same.

## A `from` for your own type: `![N: usize]`

`from` is an ordinary function that takes an array. The length of an array is part of its type, so a function for arrays of any length has a parameter for it, `N: usize`:

```slang run
struct Average {
    sum: f64;
    count: usize;

    fun from![N: usize](values: [N]f64) -> Self {
        var sum = 0.0;
        for v <- values { sum += v; }
        return Average.{ sum: sum, count: N }; // `N` is a number in here
    }
}

fun main() {
    const weights = Average.from([1.5, 2.5, 5.0]); // N is 3
    println(weights.sum / weights.count as f64);
}
```

```text output
3
```

The compiler makes one such function for each length that is used. When it is long, let it call another one that takes a slice, `[]f64`, which exists only once.

## What to use

| You need | Use |
| --- | --- |
| a list | `Vec![T]` |
| a fixed number of values | an array, `[8]T` |
| to find a value by its name or number | `HashMap![K, V]` |
| to know whether you have seen something | `HashSet![T]` |
| first come, first served | `Deque![T]` |
| the greatest first, while more come in | `BinaryHeap![T]` |

## Going on

- Dividing a program into parts: [Modules and tests](modules.md).
- Your own types as keys, and `[]` for them: [Operators](operators.md#keys-of-a-hash-map-hash).
- All methods: [`std.collections`](../library/packages.md#32-stdcollections).
