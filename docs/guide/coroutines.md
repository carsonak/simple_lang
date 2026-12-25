# Doing several things at once

Whoever makes breakfast does not watch the eggs until they are done and only then puts bread into the toaster. Both take time without needing attention, so they can go on together. Programs often are in the same place: they wait for a file, for another computer, or for a long computation.

In this chapter we let a program make breakfast, first one step after the other, then all at once. On the way we meet tasks, channels and locks, and what the compiler does to keep them from getting in each other's way.

## At a glance

- `cor f(x)` starts `f` beside the rest of the program and gives a `Task![T]`. `wait` gets its result.
- A task belongs to whoever holds it. When the task is destroyed before anybody waited for it, it is cancelled.
- Coroutines hand values to each other through a **channel**, `Chan![T]`, or share one behind a **lock**, `sync.Mutex![T]`.
- The compiler refuses programs in which two coroutines could change the same value at the same time ([`S0043`](../errors/S0043.md)).

## One thing after the other

`time.sleep` waits. Here it stands for any work that takes a while:

```slang run
import std.time;

fun cook(what: str, how_long: time.Duration) {
    println(f"{what}: started");
    time.sleep(how_long);
    println(f"{what}: ready");
}

fun main() {
    cook("eggs", time.millis(300));
    cook("toast", time.millis(100)); // begins when the eggs are ready
}
```

```text output
eggs: started
eggs: ready
toast: started
toast: ready
```

The toast has to wait for the eggs, although nobody is using the toaster.

## Starting a task: `cor` and `wait`

Put `cor` in front of a call, and it runs on its own while the program goes on:

```slang run
import std.time;

fun cook(what: str, how_long: time.Duration) {
    time.sleep(how_long);
    println(f"{what}: ready");
}

fun main() {
    const eggs = cor cook("eggs", time.millis(300)); // does not wait for `cook`
    const toast = cor cook("toast", time.millis(100));
    println("both are on");
    wait eggs;
    wait toast; // ready long ago, so this goes on at once
    println("breakfast!");
}
```

```text output
both are on
toast: ready
eggs: ready
breakfast!
```

Now breakfast takes as long as the slowest part of it, and no longer as long as all parts together:

![One after the other, breakfast takes 400 milliseconds. With a task for the eggs and one for the toast it takes 300, because both cook at the same time while main waits.](../images/breakfast.svg)

Two words are new. `cor` starts a **coroutine**, a function that runs beside the others, and gives you its **task**, a value of type `Task![T]` that stands for the work that is going on. `wait` stops here until the task has finished.

The function `cook` is an ordinary one. Whether it runs now or beside the rest is decided where it is called, so there is no second kind of function to learn, and any function can wait.

> [!TIP]
> **Try it:** remove the line `wait eggs;`. The compiler warns that `eggs` is never used, and breakfast is served without eggs. A task whose handle goes out of scope without a `wait` is [cancelled](coroutines.md#cancelling-tasks-and-timeouts-cancel-and-wait_timeout).

## Getting a result

`wait` also gives what the function returned. A `cor` call of a function that returns an `i64` is a `Task![i64]`, and waiting for it gives the `i64`:

```slang run
fun count_to(end: i64) -> i64 {
    var sum = 0;
    for n <- 1..end + 1 { sum += n; }
    return sum;
}

fun main() {
    const small = cor count_to(10);
    const large = cor count_to(1_000_000);
    println(f"{wait small} and {wait large}");
}
```

```text output
55 and 500000500000
```

This time the tasks do not sleep, they compute. A program uses all processor cores of the machine, so two tasks that compute are done in about half the time when two cores are free.

A result can be waited for once. `wait` takes the task over, so after `wait small` the name `small` is empty, as after a [`move`](ownership.md#giving-a-value-away-move), and a second `wait small` is an [`S0012`](../errors/S0012.md).

## Many tasks: `Task.all` and `Task.race`

Tasks are values. They fit into a `Vec`, and `Task.all` waits for all of them:

```slang run
import std.collections;
import std.time;

fun price_of(item: str) -> usize {
    time.sleep(time.millis(10)); // asking the shop takes a moment
    return item.len() * 2;
}

fun main() {
    const list = ["eggs", "bread", "butter", "marmalade"];
    var asked = collections.Vec![Task![usize]]();
    for item <- list { asked.push(cor price_of(item)); }

    const prices = Task.all(move asked); // a `Vec![usize]`
    for i <- 0..list.len() { println(f"{list[i]}: {prices[i]}"); }
}
```

```text output
eggs: 8
bread: 10
butter: 12
marmalade: 18
```

The prices come back in the order of the tasks, whichever was done first. All four questions together take about as long as one, and it would not be much longer with thousands of them: a coroutine that waits needs only a little memory, and no thread of the system.

`Task.race` is for the opposite wish. It returns the first result to finish and cancels the rest:

```slang run
import std.collections;
import std.time;

fun ask(shop: str, answers_after: time.Duration) -> String {
    time.sleep(answers_after);
    return String(shop);
}

fun main() {
    var asked = collections.Vec![Task![String]]();
    asked.push(cor ask("the market", time.millis(500)));
    asked.push(cor ask("the corner shop", time.millis(20)));
    const first = Task.race(move asked); // the market is no longer asked
    println(f"{first} has eggs");
}
```

```text output
the corner shop has eggs
```

When `Task.race` returns, the other tasks have ended, and their destructors have run.

## Two tasks, one variable: `S0043`

Let two tasks count in the same variable:

```slang reject=S0043
fun add_eggs(basket: *mut i64) { basket.* += 6; }

fun main() {
    var basket = 0;
    const ann = cor add_eggs(basket.&mut);
    const bob = cor add_eggs(basket.&mut); // S0043: `ann` may still be using it
    wait ann;
    wait bob;
    println(basket);
}
```

The compiler refuses this with [`S0043`](../errors/S0043.md). `basket.* += 6` reads the number, adds to it, and writes it back. Both tasks could read `0` at the same moment, both would write `6`, and six eggs would be gone. This is called a **data race**. In many languages such a program runs, is right most of the time, and wrong on the day it matters.

There are three ways out. Try them in this order:

1. Let each task **return** its part, and put the parts together after `wait`, as above.
2. **Send** the parts through a channel.
3. **Share** the variable with a lock.

Reading is no problem. Any number of tasks may have a `*T` to the same value, as long as nobody changes it.

### Each task its own part: `split_at`

Two tasks can also work on one list, if each has a part of its own. `split_at` cuts a slice in two, and the compiler knows that the parts do not overlap:

```slang run
fun boil(eggs: []mut str) {
    for i <- 0..eggs.len() { eggs[i] = "boiled"; }
}

fun main() {
    var eggs = ["raw", "raw", "raw", "raw"];
    {
        const (left, right) = eggs[..].split_at(2);
        const ann = cor boil(left);
        const bob = cor boil(right);
        wait ann;
        wait bob;
    }
    println(f"{eggs}");
}
```

```text output
["boiled", "boiled", "boiled", "boiled"]
```

Until both tasks are done, `eggs` itself cannot be used.

## Channels: `Chan![T]`

A channel is a pipe between coroutines: one puts values in, another takes them out.

```slang run
fun lay_eggs(basket: Chan![str]) {
    basket <- "a brown egg"; // waits until somebody takes it
    basket <- "a white egg";
    basket.close();          // no more will come
}

fun main() {
    const basket = Chan![str]();
    cor lay_eggs(basket.dup());
    for egg <- basket { println(egg); } // until the channel is closed
    println("no more eggs");
}
```

```text output
a brown egg
a white egg
no more eggs
```

- `Chan![str]()` makes a channel for values of type `str`.
- `basket <- value` sends. It waits until somebody takes the value.
- `<-basket` receives one value. It waits until there is one. The loop `for egg <- basket` receives until the channel is closed.
- `basket.close()` says that nothing more will come. Without it, the loop would wait for a third egg that [never comes](coroutines.md#deadlocks-when-everybody-waits-rt0026). Whoever sends should be the one to close: sending on a closed channel stops the program ([`RT0007`](../errors/RT0007.md)).
- `basket.dup()` gives the task its own handle to the same channel.

Here `cor` stands without a name for the task. Such a task is **detached**: nobody waits for it, nobody cancels it, and it may run until `main` returns.

### Sending text

What goes through a channel has to stand on its own. `"a brown egg"` does: it is written in the program and always there. Any other `str` only points to text that somebody else owns and may give back at any moment. The compiler refuses to send it, with `S0043` as well, so send a `String` instead: `basket <- String(name)`. The same holds for slices and other references, and for what a detached task gets.

### Room for some values: `cap`

`Chan![str](cap: 10)` has room for ten values. Sending waits only when it is full, so the sender can work ahead. Start without a `cap`, and add one when you have measured that waiting costs time.

### Waiting for whatever comes first: `select`

`select` waits for several channels and does what goes with the first that is ready:

```slang run
import std.time;

fun ring_after(bell: Chan![String], delay: time.Duration, who: str) {
    time.sleep(delay);
    bell <- String(who);
}

fun main() {
    const door = Chan![String]();
    const phone = Chan![String]();
    cor ring_after(door.dup(), time.millis(300), "the neighbour");
    cor ring_after(phone.dup(), time.millis(20), "Ann");

    for _ <- 0..2 {
        select { // one arm runs in each round
            const who <- door { println(f"at the door: {who}"); }
            const who <- phone { println(f"on the phone: {who}"); }
        }
    }
}
```

```text output
on the phone: Ann
at the door: the neighbour
```

With an arm `_ { ... }`, `select` does not wait at all. It runs that arm when no channel is ready, so a program can look whether there is something to do and otherwise go on:

```slang run
fun main() {
    const orders = Chan![str](cap: 2);
    orders <- "two eggs"; // there is room, so this does not wait
    for _ <- 0..2 {
        select {
            const order <- orders { println(f"cooking {order}"); }
            _ { println("no orders, wiping the table"); }
        }
    }
}
```

```text output
cooking two eggs
no orders, wiping the table
```

## Sharing with a lock: `Mutex`

Sometimes several coroutines really have to change one value. `sync.Mutex` keeps it and lets one of them in at a time:

```slang run
import std.sync;

fun add_eggs(basket: *sync.Mutex![i64], times: i64) {
    for _ <- 0..times {
        var eggs = basket.lock(); // waits until nobody else has the basket
        eggs.* += 1;
    } // `eggs` ends here, in each round, and unlocks the basket
}

fun main() {
    const basket = sync.Mutex(0);
    const ann = cor add_eggs(basket.&, 500);
    const bob = cor add_eggs(basket.&, 500);
    wait ann;
    wait bob;
    println(f"{basket.lock().*} eggs");
}
```

```text output
1000 eggs
```

`lock()` returns a **guard**, here `eggs`, which gives access to the value. There is no `unlock` to forget: the destructor of the guard does it at the end of the block. The value can only be reached through the guard, so it cannot be used without the lock by mistake.

> [!WARNING]
> Keep the locked scope short, because other coroutines wait until the guard ends. And do not lock the same `Mutex` again while you have its guard. The coroutine would wait for itself, so the program stops with [`RT0023`](../errors/RT0023.md).

### When nobody waits for the task: `Arc![Mutex![T]]`

In the example above, both tasks borrow the basket, and `main` waits for them before the basket ends. A detached task promises nothing of that kind. It might still be running when the basket is gone, so the compiler does not let it borrow anything. Give each task a share of the ownership instead, with an [`Arc`](memory.md#between-coroutines-arc) around the `Mutex`:

```slang run
import std.sync;

fun add_eggs(basket: sync.Arc![sync.Mutex![i64]], done: Chan![bool]) {
    {
        var eggs = basket.lock();
        eggs.* += 6;
    } // unlocked here, before anybody hears that we are done
    done <- true;
}

fun main() {
    const basket = sync.Arc(sync.Mutex(0));
    const done = Chan![bool]();
    cor add_eggs(basket.dup(), done.dup()); // detached: each has a share of its own
    cor add_eggs(basket.dup(), done.dup());
    for _ <- 0..2 { _ = <-done; } // `_ =`: only the arrival counts, not the value
    println(f"{basket.lock().*} eggs");
}
```

```text output
12 eggs
```

The basket ends with its last owner, whether that is `main` or one of the tasks. The `_ =` is there because the compiler does not let a value go unused in silence ([`S0037`](../errors/S0037.md)).

### Counting without a lock: `Atomic`

For a single number, a lock is more than you need. The operations of a `sync.Atomic` happen as a whole, so none of them can get lost between the reading and the writing of another:

```slang run
import std.sync;

fun wash(clean: *sync.Atomic![i64], plates: i64) {
    for _ <- 0..plates { _ = clean.fetch_add(1); } // returns the number before
}

fun main() {
    const clean = sync.Atomic![i64](); // starts at 0
    const ann = cor wash(clean.&, 500);
    const bob = cor wash(clean.&, 500);
    wait ann;
    wait bob;
    println(f"{clean.load()} clean plates");
}
```

```text output
1000 clean plates
```

An `Atomic` protects one number, not two that belong together. As soon as one value has to fit another, use a `Mutex` around both.

## Cancelling tasks and timeouts: `cancel` and `wait_timeout`

A task that is no longer needed can be stopped:

```slang run
import std.time;

struct Stove {
    name: str;
    fun drop(self: *mut Self) { println(f"{self.name} is off"); }
}

fun simmer(started: Chan![bool]) {
    const _stove = Stove.{ name: "the stove" };
    started <- true;
    for { time.sleep(time.millis(10)); } // without an end of its own
}

fun main() {
    const started = Chan![bool]();
    const soup = cor simmer(started.dup());
    _ = <-started; // now the stove is on
    println("we are leaving");
    soup.cancel(); // returns when `_stove` has been destroyed
    println("the house is safe");
}
```

```text output
we are leaving
the stove is off
the house is safe
```

`cancel` does not tear the task down in the middle of a line. The task ends the next time it waits or a loop starts over, and its [destructors](ownership.md#owned-values-and-destructors-drop) run as always. `cancel` returns when they are done, so nothing is left behind.

The same happens when a task goes out of scope without `wait`, for example because the function that started it returns early after an error. A task never outlives the place that keeps it, unless you detach it.

To stop waiting after some time, use `wait_timeout`. It gives a `Result`: `Ok` with what the task returned, or `Err` with the task itself, which is still running:

```slang run
import std.time;

fun bake() -> str {
    time.sleep(time.hours(1));
    return "bread";
}

fun main() {
    const oven = cor bake();
    match oven.wait_timeout(time.millis(20)) {
        Ok(food) => { println(f"we have {food}"); }
        Err(still_baking) => {
            println("too slow, we take toast");
            still_baking.cancel(); // or `wait still_baking`, to give it more time
        }
    }
}
```

```text output
too slow, we take toast
```

## Deadlocks, when everybody waits: `RT0026`

The cook waits for the eggs, and nobody brings any:

```slang trap=RT0026
fun main() {
    const eggs = Chan![str]();
    println(<-eggs); // RT0026: no other coroutine is left that could send
}
```

This is a **deadlock**. Such a program would be stuck forever, so simple_lang stops it with [`RT0026`](../errors/RT0026.md). For each coroutine it shows what it waits for, and in which line:

```text
panic[RT0026]: every coroutine waits, and nothing is left that could wake one
  waiting for somebody who sends on a channel
  at main (breakfast.sl:3)
```

The usual reasons are a channel that nobody closes, and two coroutines that take the same two locks in different order: each gets one of them, and waits for the other. Against the first, let the side that sends close the channel when it is done. Against the second, take locks in the same order everywhere.

> [!TIP]
> A deadlock between two locks may show up only once in a thousand runs. `slangc test --race` and `slangc build --race` make programs that stop as soon as locks are taken in different orders, even when nobody had to wait ([`RT0028`](../errors/RT0028.md)). They also report data races that the compiler cannot see, such as those in `@[unsafe]` code. They run much slower, so this is for tests.

## Starting a function that you were given

The kitchen's helper gets a function and starts it twice. The type `fun(i64) -> i64` alone would not allow that ([`S0043`](../errors/S0043.md)), because it does not say what the function brings along. The mark `@[coroutines(any)]` does: only a function that several coroutines may call fits.

```slang run
fun twice(job: @[coroutines(any)] fun(i64) -> i64) -> i64 {
    const ann = cor job(1);
    const bob = cor job(2);
    return wait ann + wait bob;
}

fun main() {
    const eggs = 6;
    println(twice(fun[eggs](helper: i64) -> i64 { return eggs * helper; }));
}
```

```text output
18
```

A closure that captured an `Rc`, or a `*mut` to one of your variables, is refused where you pass it in, and the message names what it captured.

## What to use

| You want to | Use |
| --- | --- |
| run something beside the rest, and have its result | `const t = cor f();` and `wait t` |
| wait for many tasks | `Task.all`, or `Task.race` for the first |
| hand values from one coroutine to another | a channel, `Chan![T]` |
| wait for the first of several things | `select` |
| change one value from several coroutines | `sync.Mutex`; for a plain number, `sync.Atomic` |
| share it with a detached task | the same in a `sync.Arc` |
| let many read and few change | `sync.RwLock` |
| let at most `n` work at the same time | `sync.Semaphore` |
| give up after some time | `t.wait_timeout(...)` |

Not everything gets faster. Starting a coroutine costs little, but not nothing: a task for each number of a sum is slower than a loop. Start a task for something that waits, or that computes for longer than a few thousandths of a second.

## Going on

- How coroutines run, and the settings of a program: [Memory and coroutines](../memory_and_coroutines.md#5-coroutines).
- All methods of the locks: [`std.sync`](../library/packages.md#34-stdsync).
- What may be shared, exactly: [References](../reference/control_flow_and_ownership.md#references-t-mut-t-t-str).
