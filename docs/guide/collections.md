# Collections

`std.collections` has the containers that can grow:

| Type | For |
| --- | --- |
| `Vec![T]` | A list in order, with fast access by position |
| `HashMap![K, V]` | Finding a value by its key |
| `HashSet![T]` | Knowing whether something is there |
| `Deque![T]` | Adding and removing at both ends |
| `BinaryHeap![T]` | Always taking out the greatest |

Each starts empty with `Type()`, or with the elements of a list with `Type.from`:

```slang run
import std.collections;

fun main() {
    var primes = collections.Vec.from([2, 3, 5]);
    primes.push(7);
    println(f"{primes.len()} {primes[3]}");

    const capitals = collections.HashMap.from([("France", "Paris"), ("Kenya", "Nairobi")]);
    println(capitals["Kenya"]);

    const seen = collections.HashSet.from(["a", "b", "a"]);
    println(f"{seen.len()} {seen.contains("b")}");
}
```

```text output
4 7
Nairobi
2 true
```

The element types come from the list. All elements of a list have one type; write it out if it should be another one, as in `Vec![u8].from([1, 2])`. An empty list says nothing about its elements, so `Vec.from([])` is an error, and `Vec![u8]()` is the way to begin with none. When a key occurs twice, the last entry stays.

Collections made in a [`region`](memory.md#many-values-that-end-together-region) block take their memory from that region, whether with `Type()` or `Type.from`.

## Who owns the elements

A collection owns what is in it. `push` and `insert` take a value over, so a `String` in a variable is given with `move`, and the variable is empty afterwards. `pop` and `remove` give a value back, and `get` and `[]` only lend it. The chapter on [ownership](ownership.md) explains these words from the beginning.

A loop lends the elements as well. With `move`, it takes the collection, and each round owns its element:

```slang run
import std.collections;

fun main() {
    const names = collections.Vec.from([String("Ada"), String("Bo"), String("Cy")]);
    for name <- names {
        print(f"{name}. ");
    }
    println("Done.");

    var long = collections.Vec![String]();
    for name <- move names {
        if name.len() > 2 {
            long.push(move name);
        }
    }
    println(f"{long.len()} {long[0]}");
}
```

```text output
Ada. Bo. Cy. Done.
1 Ada
```

After `for name <- move names`, `names` is gone. What a round does not move on is destroyed at its end, and what a `break` leaves over, with the loop. Arrays work the same way.

## Room

`Vec![T](cap: 100)` takes memory for 100 elements at once, so that adding them never moves what is there. This means elements for every collection, also for `HashMap`. Without `cap`, nothing is taken until the first element comes.

## A type of your own with a list of elements

`from` is an ordinary function. The length of an array is part of its type, and a function that takes any length has a parameter for it, which is declared with `: usize`:

```slang run
struct Average {
    sum: f64;
    count: usize;

    fun from![N: usize](values: [N]f64) -> Self {
        var sum = 0.0;
        for v <- values {
            sum += v;
        }
        return Average.{ sum: sum, count: N };
    }
}

fun main() {
    const a = Average.from([1.5, 2.5, 5.0]);
    println(a.sum / a.count as f64);
}
```

```text output
3
```

The function is compiled once for each length that is used. If it is long, let it call another one that takes a slice, `[]f64`, which exists only once.
