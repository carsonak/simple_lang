# Doing several things at once

Whoever makes breakfast does not watch the eggs until they are done and only then puts bread into the toaster. Both take time without needing attention, so they can go on together. Programs often are in the same place: they wait for a file, for another computer, or for a long computation.

In this chapter we let a program make breakfast, first one step after the other, then all at once. On the way we meet tasks, channels and locks, and what the compiler does to keep them from getting in each other's way.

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
    cook("toast", time.millis(20));
}
```

```text output
eggs: started
eggs: ready
toast: started
toast: ready
```

The toast has to wait for the eggs, although nobody is using the toaster.

## Starting a task

Put `cor` in front of a call, and it runs on its own while the program goes on:

```slang run
import std.time;

fun cook(what: str, how_long: time.Duration) {
    time.sleep(how_long);
    println(f"{what}: ready");
}

fun main() {
    const eggs = cor cook("eggs", time.millis(300));
    const toast = cor cook("toast", time.millis(20));
    println("both are on");
    wait eggs;
    wait toast;
    println("breakfast!");
}
```

```text output
both are on
toast: ready
eggs: ready
breakfast!
```

Two words are new:

- `cor` starts a **coroutine**: a function that runs beside the others. What you get back is its **task**, which stands for the work that is going on.
- `wait` stops here until the task has finished.

The function `cook` is an ordinary one. Whether it runs now or beside the rest is decided where it is called, so there is no second kind of function to learn.

**Try it:** remove the line `wait eggs;`. The compiler warns that `eggs` is never used, and the eggs are not ready before breakfast: a task that nobody keeps is [stopped](coroutines.md#stopping-a-task).

## Getting a result

`wait` also gives what the function returned:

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

A result can be waited for once. After `wait small`, the name `small` is empty, as after a [`move`](ownership.md#giving-a-value-away).

## Many tasks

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

    const prices = Task.all(move asked);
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

`Task.race` is for the opposite wish. It gives the first result there is, and stops the others.

## Two tasks, one variable

Let two tasks count in the same variable:

```slang reject=S0043
fun add_eggs(basket: *mut i64) { basket.* += 6; }

fun main() {
    var basket = 0;
    const ann = cor add_eggs(basket.&mut);
    const bob = cor add_eggs(basket.&mut);
    wait ann;
    wait bob;
    println(basket);
}
```

The compiler refuses this with [`S0043`](../errors/S0043.md). Both tasks could read `0` at the same moment, both would write `6`, and six eggs would be gone. In many languages such a program runs, is right most of the time, and wrong on the day it matters.

There are three ways out. Try them in this order:

1. Let each task **return** its part, and put the parts together after `wait`, as above.
2. **Send** the parts through a channel.
3. **Share** the variable with a lock.

## Channels

A channel is a pipe between coroutines: one puts values in, another takes them out.

```slang run
fun lay_eggs(basket: Chan![str]) {
    basket <- "a brown egg";
    basket <- "a white egg";
    basket.close();
}

fun main() {
    const basket = Chan![str]();
    cor lay_eggs(basket.dup());
    for egg <- basket { println(egg); }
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
- `basket.close()` says that nothing more will come. Without it, the loop would wait for a third egg that [never comes](coroutines.md#when-everybody-waits).
- `basket.dup()` gives the task its own handle to the same channel.

Here `cor` stands without a name for the task. Such a task is **detached**: nobody waits for it, and it may run until the program ends.

### Sending text

What goes through a channel has to stand on its own. `"a brown egg"` does: it is written in the program and always there. Any other `str` only points to text that somebody else owns and may give back at any moment, so the compiler asks you to send a `String` instead: `basket <- String(name)`. The same holds for slices and other references.

### Room for some values

`Chan![str](cap: 10)` has room for ten values. Sending waits only when it is full, so the sender can work ahead. Start without a `cap`, and add one when you have measured that waiting costs time.

### Waiting for whatever comes first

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
        select {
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

With an arm `_ { ... }`, `select` does not wait: it runs that arm when no channel is ready.

## Sharing with a lock

Sometimes several coroutines really have to change one value. `sync.Mutex` keeps it and lets one of them in at a time:

```slang run
import std.sync;

fun add_eggs(basket: *sync.Mutex![i64], times: i64) {
    for _ <- 0..times {
        var eggs = basket.lock();
        eggs.* += 1;
    }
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

`lock()` waits until nobody else has the value, and gives access to it. There is no `unlock` to forget: the access ends with the block in which `eggs` was made, here with each turn of the loop. The value can only be reached through the lock, so it cannot be used without one by mistake.

Keep the block short, since the others wait meanwhile.

## Stopping a task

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
    for { time.sleep(time.millis(10)); }
}

fun main() {
    const started = Chan![bool]();
    const soup = cor simmer(started.dup());
    _ = <-started;
    println("we are leaving");
    soup.cancel();
    println("the house is safe");
}
```

```text output
we are leaving
the stove is off
the house is safe
```

`cancel` does not tear the task down in the middle of a line. The task ends the next time it waits or a loop starts over, and its [destructors](ownership.md#values-that-belong-to-somebody) run as always. `cancel` returns when they are done, so nothing is left behind.

The same happens when a task goes away without `wait`, for example because the function that started it returns early after an error. A task never outlives the place that keeps it, unless you detach it.

To stop waiting after some time, use `wait_timeout`:

```slang run
import std.time;

fun bake() -> str {
    time.sleep(time.hours(1));
    return "bread";
}

fun main() {
    const oven = cor bake();
    match oven.wait_timeout(time.millis(20)) {
        Result.Ok(food) => println(f"we have {food}"),
        Result.Err(still_baking) => {
            println("too slow, we take toast");
            still_baking.cancel();
        },
    };
}
```

```text output
too slow, we take toast
```

After the time is up you get the task back and decide: stop it, or wait again.

## When everybody waits

The cook waits for the eggs, and nobody brings any:

```slang trap=RT0026
fun main() {
    const eggs = Chan![str]();
    println(<-eggs);
}
```

Such a program would be stuck forever. simple_lang notices and stops it with [`RT0026`](../errors/RT0026.md). For each coroutine it shows what it waits for, and in which line:

```text
panic[RT0026]: every coroutine waits, and nothing is left that could wake one
  waiting for somebody who sends on a channel
  at main (breakfast.sl:3)
```

The usual reasons are a channel that nobody closes, and two coroutines that take the same two locks in different order.

## What to use

| You want to | Use |
| --- | --- |
| run something beside the rest, and have its result | `const t = cor f();` and `wait t` |
| wait for many tasks | `Task.all`, or `Task.race` for the first |
| hand values from one coroutine to another | a channel |
| wait for the first of several things | `select` |
| change one value from several coroutines | `sync.Mutex`; for a plain number, `sync.Atomic` |
| let many read and few change | `sync.RwLock` |
| let at most `n` work at the same time | `sync.Semaphore` |
| give up after some time | `t.wait_timeout(...)` |

Not everything gets faster. Starting a coroutine costs little, but not nothing: a task for each number of a sum is slower than a loop. Start a task for something that waits, or that computes for longer than a few thousandths of a second.

## Going on

- How coroutines run, and the settings of a program: [Memory and coroutines](../memory_and_coroutines.md#5-coroutines).
- What may be shared, exactly: [References](../reference/control_flow_and_ownership.md#references-t-mut-t-t-str).
- `slangc test --race` and `slangc build --race` make programs that report when coroutines use the same memory in a way the compiler could not see, for example in `@[unsafe]` code. They run much slower, so this is for tests.
