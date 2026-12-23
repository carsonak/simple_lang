# Modules and tests

## A directory is a module

A program of one file needs nothing else. A larger one is a directory with a `slang.toml`:

```text
shop/
├── slang.toml
├── main.sl
└── prices/
    ├── prices.sl
    └── tax.sl
```

```text
[package]
name = "shop"
```

All files of a directory form one module and see each other's names. `prices.sl` uses `with_tax` from the file beside it without an import:

```slang file=prices/tax.sl
fun with_tax(cents: i64) -> i64 { return cents * 120 / 100; }
```

```slang file=prices/prices.sl
pub fun total(cents: []i64) -> i64 {
    var sum = 0;
    for price <- cents { sum += price; }
    return with_tax(sum);
}
```

Other modules import it by the name of the directory, and write that name in front:

```slang run
import prices;

fun main() {
    println(f"{prices.total([100, 250])}");
}
```

```text output
420
```

`pub` marks what is meant for other modules: functions, types, constants, methods, and each field of a struct. Leave it out for everything else. Using a private name of another module is an error (`S0051`).

A struct whose fields are private can promise something about them, because only its own module changes them:

```slang
/// A share of something, from 0 to 100.
pub struct Percent {
    value: i64;
    pub fun new(value: i64) -> Self {
        return Percent.{ value: if value > 100 { yield 100; } else { yield value; } };
    }
    pub fun get(self: *Self) -> i64 { return self.value; }
}
```

- A module in `a/b/c` is imported with `import a.b.c;` and used as `c`.
- `import a.b.c as other;` gives it another name in this file.
- An import counts for one file. Each file lists what it uses.
- Modules cannot import each other in a circle (`M0002`). Put what both need into a third one.

The standard library is imported in the same way: `import std.env;`. `Option`, `Result`, and `Ordering` need no import.

### Builds reuse what did not change

Each module is compiled once and kept in a cache, so the next `build`, `run`, or `test` only compiles the modules that changed. A new body for a function recompiles its own module; a new signature or type recompiles the modules that import it too. This needs no option, and optimised builds benefit as well.

`slangc cache` shows where the cache is and how much it holds. It keeps 1 GiB at most; set another size in `slang.toml`, or put the cache elsewhere:

```toml
[cache]
dir = "build/cache"
limit = "4G"
```

`slangc cache --clean` empties it. That is never needed for correct builds, only to free the space.

### Profiles and build settings

A profile is a set of options with a name, chosen with `--profile`. `dev` is the default: no optimisation, and every check while the program runs. `--profile=release` builds with `-O2` and shows only function names when the program stops on an error. `slang.toml` sets options for every profile in `[build]`, changes a profile in `[profile.<name>]`, or makes a new one that starts from another:

```toml
[build]
target-cpu = "x86-64-v3"

[profile.release]
opt-level = 3

[profile.bench]
inherits = "release"
frame-pointers = true
```

The settings are `opt-level` (0 to 3), `target-cpu`, `trace` (`"none"`, `"names"`, `"lines"`), `overflow-checks` and `frame-pointers`. An option on the command line wins over the profile, which wins over `[build]`. Without `target-cpu` anywhere, `run` and `test` use the processor they run on and `build` makes a program for any processor of its kind.

## Tests

Tests stand in files that end in `_test.sl`, beside the code that they test. They belong to the same module, so they reach names without `pub` too:

```slang test
fun double(x: i64) -> i64 { return 2 * x; }

@[test]
fun doubles() {
    assert(double(21) == 42);
    assert(double(0) == 0);
}

@[test]
@[traps("RT0010")]
fun stops_outside_of_the_array() {
    const items = [1, 2, 3];
    var i = 0;
    for _ <- 0..5 { i += 1; }
    println(f"{items[i]}");
}
```

`slangc test` runs all of them, each in its own process, and `slangc test --filter=double` some of them. A test fails when it stops or returns an `Err`. With `@[traps("RT0010")]` it has to stop, with exactly this code.

`assert` ends the test. `check` takes the same arguments, records the failure, and goes on, so that one run shows every case that is wrong:

```slang test
fun double(x: i64) -> i64 { return 2 * x; }

struct Case { name: str; input: i64; want: i64; }

@[test]
fun doubles_everything() {
    const cases = [
        Case.{ name: "zero", input: 0, want: 0 },
        Case.{ name: "positive", input: 21, want: 42 },
        Case.{ name: "negative", input: -3, want: -6 },
    ];
    for c <- cases {
        check(double(c.input) == c.want, msg: c.name);
    }
}
```

Use `assert` for what the next lines rely on, such as the length of a list before its first element is read, and `check` for the rest. `check` exists only in test files.

All tests run, also after a failure. `slangc test --fail-fast` stops at the first one.

### Preparing and cleaning up

What a test needs is made by a function that it calls, and cleaned up by a [destructor](ownership.md#owned-values-and-destructors-drop), the method `drop`, which runs when a value ends:

```slang test
import std.fs;
import std.testing;

struct Notes {
    path: String;

    fun new() -> Notes {
        const path = f"{testing.temp_dir()}/notes.txt";
        assert(fs.write_all(path as str, b"first").is_ok());
        return Notes.{ path: path };
    }

    fun drop(self: *mut Self) { println("no longer used"); }
}

@[test]
fun notes_can_be_read() {
    const notes = Notes();
    check(fs.read_all(notes.path[..]).is_ok());
}
```

A test that stops runs no destructors. Files therefore belong in `testing.temp_dir()`, a directory of the test's own, which `slangc test` removes in every case.
