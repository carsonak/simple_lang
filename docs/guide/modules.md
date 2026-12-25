# Modules and tests

A small shop is one room. When it grows, it gets departments, and each has a counter in front and a back room behind it. Customers talk to the person at the counter. How the shelves in the back room are arranged is nobody else's business, so the department can rearrange them without asking anybody.

A program grows in the same way. Its departments are **modules**: each one is a directory, what is marked `pub` stands on the counter, and the rest stays in the back room. This chapter builds such a shop, tests it, and looks at the settings for building it.

## At a glance

- A directory is a module. All of its files belong together and see each other's names.
- `import prices;` makes the module `prices` known in this file, and its names are used as `prices.total(...)`.
- Only what is marked `pub` can be used from outside.
- Tests are functions with `@[test]` in files that end in `_test.sl`. `slangc test` runs them.
- `slang.toml` holds the name of the project and its build settings.

## A directory is a module: `import` and `pub`

A program of one file needs nothing else. A larger one is a directory with a file `slang.toml` in it:

```text
shop/
├── slang.toml
├── main.sl
└── prices/
    ├── prices.sl
    └── tax.sl
```

At first, `slang.toml` only says what the project is called:

```toml
[package]
name = "shop"
```

`slangc run`, inside this directory, runs the program in `main.sl`. The name is a habit and not a rule: a program is the file with `fun main` in it, whatever it is called.

The directory `prices` is a module. Its two files belong together, so `prices.sl` can use `with_tax` from `tax.sl` without an import:

```slang file=prices/tax.sl
/// Adds 20 percent.
fun with_tax(cents: i64) -> i64 { return cents * 120 / 100; }
```

```slang file=prices/prices.sl
/// What a customer pays for some things.
pub fun total(cents: []i64) -> i64 { // `pub`: this one is for customers
    var sum = 0;
    for price <- cents { sum += price; }
    return with_tax(sum);
}
```

Another module imports it by the name of the directory, and writes that name in front of what it uses:

```slang run
import prices;

fun main() {
    println(f"{prices.total([100, 250])} cents");
}
```

```text output
420 cents
```

![The function main calls prices.total, which is pub. It cannot call with_tax, which only prices.total uses.](../images/pub_names.svg)

`with_tax` has no `pub`, so `prices.with_tax(100)` in `main.sl` would be an error ([`S0051`](../errors/S0051.md)). That is a promise to yourself. You can rename it, change it or remove it, and only the files in `prices` have to follow. Mark as `pub` what others need, and nothing more.

- The files beside `main.sl` need no import either. They belong to the program, unless they have a `fun main` of their own: then they are programs too, and `slangc run other.sl` picks one.
- A module in a deeper directory, `a/b/c`, is imported with `import a.b.c;` and used as `c`.
- `import a.b.c as other;` gives it another name in this file.
- An import counts for its own file only, so each file shows at its top what it uses.
- The standard library is imported in the same way, as in `import std.env;`. `Option`, `Result` and `Ordering` need no import.

> [!NOTE]
> Two modules cannot import each other, neither directly nor through a third one ([`M0002`](../errors/M0002.md)). If both need the same thing, put it into a module of its own that both import.

### Private fields

`pub` is written in front of functions, types, constants and methods, and also in front of each field of a struct. A struct whose fields are private can promise something about them, because only its own module can change them:

```slang
/// A share of something, from 0 to 100.
pub struct Percent {
    value: i64; // private: other modules can neither read nor set it

    pub fun new(value: i64) -> Self {
        return Percent.{ value: if value > 100 { yield 100; } else { yield value; } };
    }

    pub fun get(self: *Self) -> i64 { return self.value; }
}
```

Other modules make a `Percent` with `Percent(30)`, and there is no way for them to get one with 130 in it.

## Tests

How do you know that the tax is right? You can run the program and look, but nobody does that again after every change. A **test** is a function that checks something and is run by `slangc test`. It stands in a file that ends in `_test.sl`, beside the code that it tests:

```slang test
fun with_tax(cents: i64) -> i64 { return cents * 120 / 100; } // stands in tax.sl

@[test]
fun adds_the_tax() {
    assert(with_tax(100) == 120);
    assert(with_tax(0) == 0);
}
```

```text
slangc test
```

This runs every test of the project, each in a process of its own, so that one that crashes does not harm the others. `slangc test --filter=tax` runs only those with `tax` in their name. The file belongs to the module `prices`, so its tests reach private functions such as `with_tax` too.

A test fails when it stops, as `assert` does if its condition is false, or when it returns an `Err`. The message shows both sides of the comparison, so you see at once what came out instead of 120.

### Many cases in one test: `check`

`assert` ends the test at the first mistake. `check` takes the same arguments, writes the failure down, and goes on. One run then shows every case that is wrong, which often tells you what the wrong ones have in common:

```slang test
fun with_tax(cents: i64) -> i64 { return cents * 120 / 100; }

struct Case { name: str; cents: i64; want: i64; }

@[test]
fun adds_the_tax() {
    const cases = [
        Case.{ name: "nothing", cents: 0, want: 0 },
        Case.{ name: "a whole result", cents: 250, want: 300 },
        Case.{ name: "rounded down", cents: 99, want: 118 },
        Case.{ name: "money back", cents: -100, want: -120 },
    ];
    for c <- cases {
        check(with_tax(c.cents) == c.want, msg: c.name); // the name says which one failed
    }
}
```

Use `assert` for what the next lines rely on, such as that a list is not empty before you read its first element. For all else there is `check`, which exists only in test files. All tests run, also after a failure, unless you write `slangc test --fail-fast`.

### Expecting a mistake: `@[traps]`

Some functions should [stop the program](errors.md#stopping-the-program-assert-and-panic) when they are used wrongly. A test can say that it expects that, and with which code:

```slang test
fun first(prices: []i64) -> i64 { return prices[0]; }

@[test]
@[traps("RT0010")]
fun an_empty_list_has_no_first_price() {
    println(first([])); // has to stop with RT0010, or the test fails
}
```

### Preparing and cleaning up

Many tests need something first, such as a file. Make it in a function that the test calls. If it has to be put away again, let a [destructor](ownership.md#owned-values-and-destructors-drop) do that, the method `drop` that runs when a value ends:

```slang test
import std.fs;
import std.testing;

struct Receipt {
    path: String;

    fun new() -> Receipt {
        const path = f"{testing.temp_dir()}/receipt.txt"; // a directory only for this test
        assert(fs.write_all(path as str, b"420 cents").is_ok());
        return Receipt.{ path: path };
    }

    fun drop(self: *mut Self) { println("no longer used"); }
}

@[test]
fun a_receipt_can_be_read() {
    const receipt = Receipt();
    check(fs.read_all(receipt.path[..]).is_ok());
} // `receipt` ends here, and its `drop` runs
```

> [!WARNING]
> A test that stops runs no destructors. So put files into `testing.temp_dir()`, a directory of the test's own. `slangc test` removes it in every case.

## Building again: the cache

The first build of a program compiles all of its modules, and those of the standard library that it uses. The result is kept, and the next `build`, `run` or `test` only compiles what changed. If you change what a function does, its own module is compiled again. If you change its parameters or a type, the modules that import it are, too. You need no option for this.

`slangc cache` shows where these results are and how much space they take. It is 1 GiB at most, and what was used longest ago goes first. `slang.toml` can set another limit or another place:

```toml
[cache]
dir = "build/cache"
limit = "4G"
```

`slangc cache --clean` empties the cache. You never need that for a correct build, only to have the space back.

## Profiles and build settings

While you write a program, you want quick builds and every check. When you hand it to others, you want it to be fast. A **profile** is a set of options with a name, chosen with `--profile`:

- `dev`, the usual one, does not optimise, and checks everything while the program runs.
- `release` builds with `-O2`, and shows only the names of functions when the program stops on an error.

In `slang.toml`, `[build]` holds options for all profiles. `[profile.<name>]` changes a profile, or makes a new one that starts from another:

```toml
[build]
target-cpu = "x86-64-v3"

[profile.release]
opt-level = 3

[profile.bench]
inherits = "release"
frame-pointers = true
```

The settings are `opt-level` (0 to 3), `target-cpu`, `trace` (`"none"`, `"names"` or `"lines"`, see [the trace](errors.md#where-it-happened-the-trace)), `overflow-checks` and `frame-pointers`. An option on the command line wins over the profile, and the profile wins over `[build]`.

### Which computer a program is for

`slangc build` makes a program that runs on every processor of the kind you have, for example on any x86-64 processor. Newer ones can do more, such as computing with more numbers at a time. `--target-cpu=native` uses all that your own processor can do, but the program may then not run on an older one. Names such as `--target-cpu=x86-64-v3` pick a level in between. `run` and `test` use the processor that they run on, unless the command line or `slang.toml` names another one.

`--target=<triple>` makes code for another 64-bit system, such as `aarch64-linux-gnu` for Linux on 64-bit ARM. [Systems and processors](../reference/systems.md) lists them and how well each is tested; a warning says when nobody has tried one. Only `build` can do that, and the processor names are those of the other architecture.

### Programs for other systems

`slangc` can make a program for 64-bit ARM on an ordinary PC, or the other way round. Such a program needs two things from the other system besides its own code:

1. **The runtime**, a library that every simple_lang program contains. Build simple_lang on the other system and copy `libslang_rt.a` and `libslang_bigint.a` into a directory with the name of that system.
2. **A linker and that system's C library**, which Linux distributions offer as a cross compiler. On Ubuntu, the package `g++-aarch64-linux-gnu` has both for ARM.

```console
$ ls runtimes/aarch64-linux-gnu
libslang_bigint.a  libslang_rt.a
$ SLANG_LIB_DIR=runtimes slangc build hello.sl --target=aarch64-linux-gnu --linker=aarch64-linux-gnu-g++ -o hello
```

`SLANG_LIB_DIR` names the directory above. Without `--linker`, `slangc` uses `clang++`, which links for every system whose C library is installed. When something is missing, the error says what it is and where it belongs.

To link the program yourself, on the other system for example, write `--emit=obj` and pass `module.o` and the two libraries to a C++ compiler.

## What to use

| You want to | Write |
| --- | --- |
| divide a program into parts | a directory for each part, and `import` |
| let other modules use something | `pub` in front of it |
| check that a function is right | `@[test]`, with `check` or `assert` |
| check that a wrong use is caught | `@[test]` and `@[traps("RT0010")]` |
| build a program for others | `slangc build --profile=release` |

## Going on

- Comparing, adding and sorting your own types: [Operators](operators.md).
- The exact rules: [Modules and manifests](../reference/modules.md).
