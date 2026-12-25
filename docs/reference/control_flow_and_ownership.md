# Language Reference: Control Flow, Labels & Ownership

## 5. Unified Control Flow, Labels, `yield` & `with`-Style `Drop`

### Conditionals & `match`

- Headers require **no parentheses**: `if cond { ... } else if other { ... } else { ... }`. <!-- rule: flow.if accept-only --> Each further branch is `else if`, and `else` alone ends the chain. <!-- rule: flow.else_if -->
- `match` arms are exhaustive: `bool` and enums need an arm for every value or variant, a `Union![...]` an arm for every member type (an interface arm covers the members that fit), and other types, `Any` among them, a `_` arm. A missing value and an arm that can never be reached are errors (`S0033`). <!-- rule: match.exhaustive -->
- Patterns may be integers (also negative, of any width, and `bigint`), `char`, `str`, and `bool` literals. A pattern must fit the type of the matched value (`S0027`). <!-- rule: match.pattern -->
- Variant payload patterns are names or `_` (`Some(x)`, `Pair(_, b)`); literal or nested payload patterns such as `Some(3)` are rejected (`S0027`). <!-- rule: match.payload -->
- Any `if`/`else`, `match`, `region`, or freestanding `{ ... }` block can produce a value via `yield`:

```slang
fun name_sign(x: i64) -> str {
    const label = if x > 0 { yield "pos"; } else { yield "non-pos"; };
    return label;
}
```

### Every Exit Has a Value

The language has no exceptions, so a declared type is a promise that every way out keeps:

- A function with a return type ends every path in a `return` of a value of that type. Reaching the closing `}` is an error (`S0032`), as is `return;` or a value of another type (`S0010`). A path that never ends (`for { ... }` without `break`) needs no `return`. <!-- rule: flow.return -->
- A block, `if`, or `match` used as a value yields on every path (`S0032`), always the same type (`S0010`). An `if` used as a value therefore needs an `else`. <!-- rule: flow.yield -->
- `yield` ends the innermost block, `if`, `match`, or `region`. One that stands as a statement has nowhere to put a value, so yielding one there is an error (`S0048`); label the construct that takes it. <!-- rule: flow.yield_unused -->
- `break` and `continue` belong to a loop around them, and a label to a construct around it (`S0011`). <!-- rule: flow.jump -->
- `yield` outside such a block is an error (`S0011`). <!-- rule: flow.yield_outside -->
- A function without a return type returns no value: `return;` is allowed and optional at the end, `return expression;` is an error, and so is using a call to it as a value (`S0010`). <!-- rule: flow.no_value -->
- `main` takes no parameters and returns nothing, `i32`, `i64`, or `Result![(), E]`; anything else is an error (`S0036`). An `Err` is printed to `stderr` and ends the program with status 1. The system passes on only the lowest 8 bits of a status, so 256 arrives as 0. <!-- rule: fun.main -->
- An error that a function can meet belongs in its type: `Result![T, E]` or `Option![T]`.
- **Parameters** are declared in this order: those without a default, then those with one (`P0014`).
- A call passes an argument for every parameter that has no default value (`S0016`), and only functions can be called (`S0013`). <!-- rule: fun.call -->
- A default is computed for each call that leaves the argument out, with the names that the function sees, not its caller. <!-- rule: fun.defaults -->
- **A default may read the parameters before it**, also `self`, and its value then holds no references: `fun part(s: str, to: usize = s.len())`. It cannot change or move them. Its own parameter and later ones are an error (`S0059`), and a value that could refer to a parameter is one too (`S0041`). The arguments that the call gives are computed first, as written, then the missing defaults from left to right, each once. In a default as in the body, a parameter comes before a constant or function of the same name. <!-- rule: fun.defaults_params -->
- **Arguments by name**: in `log("started", level: 2)`, the first argument is found by its place and the second by its name. A parameter with a default is only given by name (`S0016`), so a call always says which one it means. The others may be named too. Names come last, and each is a parameter of the function and used once (`S0056`). <!-- rule: fun.names -->
- **Any number of values**: a function takes a slice, and a call gives a list, `sum([1, 2, 3])`, or a slice that exists, `sum(values)`. Neither copies to the heap. With a default, `fun sum(xs: []i64 = [])`, the slice is given by name. A `...` before a parameter or an argument is not supported yet (`P0017`); only a C function has one, [behind its parameters](types_and_structs.md#structs--interfaces-no-class-hierarchy). <!-- rule: fun.list -->
- A function used as a value has only the types of its parameters: `fun(i64, i64) -> i64`. A call through it passes every argument by its place. Closures and the methods that a bound promises are called this way too. They declare no defaults, and an `extern` function does not either (`P0016`). <!-- rule: fun.value -->
- A call takes one option, the region in which the function puts what it allocates: `f@(region: r)(...)`. Any other name is an error, and so is giving it twice (`S0050`). <!-- rule: fun.options -->
- **Constructors**: `Type(args)` runs the type's `new`. It has no other spelling: `Type.new(args)` is an error (`S0046`). A type without `new` takes no arguments (`S0016`); `Type.{ field: value }` names its fields. <!-- rule: fun.constructor -->
- **Methods outside the body**: `fun Point.norm(self: *Self) -> f64 { ... }` gives `Point` a method, from any file of the module that declares `Point`. A generic type names its parameters, which may get bounds that only this method needs: `fun Vec![T: Ord].sort(self: *mut Self)` can be called when the elements can be ordered (`S0008` otherwise). `new` and `drop` stay in the body, and other modules write functions instead (`S0049`). A method's name exists once, wherever it is written (`S0001`). <!-- rule: fun.outside -->
- `?` returns the failure from the current function, which must fail the same way: an `Option`, or a `Result` with the same error type (`S0018`). Convert a different error first: `read().map_err(...)?`. <!-- rule: result.try -->
- Every value is used. A statement that only computes one, such as a call of a function with a result, is an error (`S0037`); `_ = f();` discards it on purpose. This also holds for the value behind a `?` and the result of a `wait`. The exceptions are `cor f();`, which starts a task that nobody waits for, and `dbg(x);`. <!-- rule: result.unused -->

### Unified `for` Loops (`then` / `finally`)

All looping forms consolidate cleanly under `for` (no `while` or `in` keyword):

1. Infinite: `for { ... }`
2. Condition: `for cond { ... }`
3. Range / iterator / channel: `for item <- items { ... }` (and optional index `for idx, item <- items { ... }`), where `items` is an array, a slice, a channel, or a value of a type with `op [..]`, `op iter` or `next`. `for i <- a..b` counts from `a` up to, but not including, `b`, both of the same fixed-width integer type; when `a` is at or past `b` it does not run. `for _ <- 0..n` repeats `n` times. <!-- rule: flow.for_range --> `for i <- (a..b).by(s)` counts in steps of `s`, down when `s` is negative: `(10..0).by(-1)` gives 10 to 1. A step that points away from the end runs nothing, and a step of 0 is an error (`S0064`) or, when only known while running, stops the program (`RT0022`). <!-- rule: flow.range_step -->
4. C-style 3-clause: `for var i = 0; i < n; i += 1 { ... }` <!-- rule: flow.for_clauses accept-only -->

Optional post-loop clauses execute cleanly in deterministic order:

- `then { ... }`: runs **only** if the loop terminated normally without `break` or `return` (with access to loop-header state when exited cleanly). <!-- rule: flow.then accept-only -->
- `finally { ... }`: **always** runs when control leaves the loop (normal completion, `break`, `return`, or coroutine unwind), **before** loop-scoped values drop and before enclosing function cleanup. <!-- rule: flow.finally -->

### Uniform `:label` Prefixes

Any control construct can be labeled via a leading `:label`:

- `:outer for row <- grid { ... break :outer; }`
- `:pick if a { ... yield :pick 1; } else { yield :pick 2; }`
- `:io { const f = File.open(path)?; ... yield :io f.read_all()?; }`
- `:m match tag { ... }` and `:arena region r { ... }`

### `Drop`-Driven `{}` Scopes (No `defer` Keyword)

There is **no `defer` keyword**. Any type implementing the compiler-recognized `Drop` interface (`fun drop(self: *mut Self)`) runs deterministically in reverse declaration order on **every exit** from its enclosing `{ ... }` block (fallthrough, `yield`, `break`, `continue`, `return`, `?`, or coroutine cancellation):

- **Python `with`-style scoping**: Freestanding `{ ... }` or `:lbl { ... }` blocks isolate resources tightly so file handles, locks, and `Region` arenas drop cleanly before continuing. <!-- rule: drop.scope accept-only -->
- **Prelude `drop`**: Early destruction uses the stdlib prelude inline function `fun drop![T: Drop](val: move T) {}`. Trivial value types (integers, raw `*T` pointers) fail at compile time if passed to `drop(...)`, while user-defined move-only resources run their destructor immediately without needing a keyword. <!-- rule: drop.call -->
- **Ad-hoc cleanup**: Raw C FFI handles and one-off rollbacks use stdlib `ScopeGuard` (`const _guard = core.guard(fun[...]() { ... });`).
- **Destruction is structural**: a struct's own `drop` runs first, then its fields are destroyed in declaration order. Enums, tuples, arrays, and unions destroy the members they hold. A `drop` method must not forward to its fields, and calling `x.drop()` directly is rejected (`S0026`). <!-- rule: drop.structural -->
- **Temporaries**: a value that nothing takes over is destroyed when its statement ends (a condition's temporaries: once the condition is evaluated). `var p = make().&;` keeps the pointee alive until `p`'s block ends. <!-- rule: drop.temporary -->

### Ownership & `move`

A value whose type needs destruction has exactly one owner. Ownership moves as follows:

| Use of an owning local `x` | Effect |
| --- | --- |
| `return x;`, `yield x;`, or `x` inside a variant, struct, tuple, or array literal that is returned or yielded | Moves `x` implicitly. |
| Any other by-value use: passing `x` to a function, assigning or storing it, sending it on a channel, `x?` | Needs `move x`, otherwise `S0023`. <!-- rule: move.needed --> |
| `x.&`, field access, operators, formatting, `match x` | Borrows; `x` keeps ownership. |

- `bigint`, `bigrat`, and `bigfloat` behave as plain numbers, and `Chan![T]`, function values, and `Any` are shared handles: using them by value duplicates them instead of requiring `move`. <!-- rule: move.shared accept-only -->
- A value reached through a field, element, pointer, or borrowed binding cannot be moved out (`S0024`): borrow it with `.&`, or replace the whole value. `ptr_read`/`ptr_write` are the unchecked escape hatch. <!-- rule: move.borrowed -->
- Using a binding that may have been moved, on any path, is an error (`S0012`). Assigning a new value makes it usable again; the old value, if still owned, is destroyed first. <!-- rule: move.use_after -->
- `match` on a fresh value or on `move x` hands the payload to the arm: bound payloads belong to their bindings, unnamed ones are destroyed when the arm ends. `match x` on a variable only borrows: its bindings refer to `x`'s payload and cannot be moved out. <!-- rule: move.match -->
- Function parameters own their argument. <!-- rule: move.parameter accept-only -->
- Copies of a function value share one environment, destroyed with the last copy, so a closure may outlive the function that created it. One that captures a reference follows the rules below. <!-- rule: fun.environment accept-only -->
- Copies of an `Any` share its content in the same way. Values that can only be moved do not fit in it (`S0025`); use `Union![...]`. <!-- rule: any.copy -->
- Moving an owned value out of a `region` block copies what it owns into the destination's memory (`yield`, `return`, `?`, and assignment to an outer variable). A value given to a function leaves as well when the function could keep it: when another argument, or what a closure captured, leads to a place outside the region (a named function never does). `str` never owns its bytes. `f"..."` gives a `String`, which takes its memory from the active region or else the heap and is destroyed with its owner. Formatting straight into `print`, `println`, or `buf.write_str` builds no string. <!-- rule: region.move_out accept-only -->
- A value that goes to another task leaves every region the same way, its memory then comes from the heap: arguments of `cor`, values sent over a channel, and what is put into an `Rc`, an `Arc` or a `Cell`. A region belongs to one task and may end before the other one does. <!-- rule: region.share accept-only -->
- `cor` starts a call of a function, a method, or a function value. Calls that the compiler provides itself, such as `println(...)` and `String(...)`, run in place and cannot be started (`S0013`). <!-- rule: coro.spawn -->
- A bare `cor f(...);` statement runs the task detached. A `Task![T]` that is kept and then dropped un-awaited is cancelled.

### References (`*T`, `*mut T`, `[]T`, `str`)

A reference does not own what it points to. The compiler checks each function on its own, and at a call looks only at the callee's signature:

- **A reference cannot outlive its target** (`S0041`). Returning a reference to a local or a temporary, storing one through a pointer the caller gave, or using one after its target's block or statement ended is an error. `const v: str = f"..."` refers to a `String` that ends with the statement; keep the `String` in a variable and lend it instead. The temporaries of a `yield` end with it, before its block's value is used, so a block cannot yield a view of a value made for the `yield`. Temporaries without a destructor last until the function returns, or until the end of the round of the loop that they are made in. The destructor of a value is a use of the references that it holds: a value with a `drop` of its own, or a task, cannot outlive what it refers to, even if nothing else uses it any more. So declare a guard after its `Mutex`, and a task after what it borrows. <!-- rule: ref.outlive -->
- **While a reference is still used, its target cannot change** (`S0042`). Assigning, moving, or lending a variable as `*mut` ends every other reference to it; using it in any way ends a `*mut` reference to it. A value has any number of `*T`, or one `*mut T`, at a time. Two fields of a struct are two targets: `s.count += 1` leaves references to `s.names` alone, but a method that gets `s` whole does not. The elements of an array or a collection are not told apart. So a `Vec` cannot change while a pointer from `get` is still used, and one call cannot get both `x.&mut` and `x.&` (it may read `x` while computing its other arguments: `v.push(v.len())`). Handing on a `*mut` you hold ends what was derived from it. Values that are used together, such as the parts of a literal, must all still be valid when the last one is made; a `for` loop uses the slice it goes through until its last round, so nothing can take the elements away, though one of them can be replaced. Changing something through a `*mut` or `[]mut`, as in `p.name = x`, ends the references that can lead to what is replaced, by their types. What is behind a pointer is checked in the same way, field by field: while `self.pages[0].&` is in use, `self.count` can change and `self.pages` cannot. The elements of a slice or collection are not told apart. The destructor of a value counts as a use here too. <!-- rule: ref.change -->
- **Signatures**: a returned reference may point into any argument, the method's object included, whose type has a place for what it points to: a `*i64` comes from a `*Vec![i64]`, but never from a `str`, so `map.get(f"k{i}")` depends only on the map. An argument can also lead there through the references that it holds, at any distance. The result then refers to what they refer to, and no longer needs the argument itself; but where a `*mut` or a type with a destructor, such as the guard of a `Mutex`, is on the way, it needs that too. A `*mut` argument that can hold references of some type may keep any argument's reference of that type. Where it holds a `T` of a type parameter, only a `T` goes there, and what a function value has captured only gets there if its result can hold it. A function that stores anything else there is an error (`S0041`), since its caller would not know: `fun keep(all: *mut Vec![str], s: *String)` cannot store `s[..]`, but could with `s: str`. Nor can it keep a `*mut T` or `[]mut T` as a `*T` or `[]T`, so `r.read(buf)` never leaves `r` with a view of `buf`: take a `*T` to keep one. A result whose type is written with type parameters alone, such as `T` or `Option![T]`, holds what was a `T` before: `v.pop()` refers to what the element did, and not to `v`. This does not hold where a function value or a method of an interface could have made the `T`. <!-- rule: ref.signature -->
- **Names in patterns and loops** (`match x { Some(v) => ... }`, `for v <- x`): a value with a destructor stays where it is, and `v` stands for it there, so `x` cannot change while `v` is used (`S0042`). Any other value is copied into `v`, so a reference to `v` ends with the arm or the iteration. <!-- rule: ref.pattern -->
- **Closures** hold the references that they capture. Calling one that captured `x.&mut` changes `x`, like any other use of a `*mut`; what an earlier call returned can then no longer be used. A closure cannot store a reference that it gets as an argument in something it captured (`S0041`), because its caller does not see what that is. <!-- rule: ref.closure -->
- **Cells**: what is stored in a `Cell`, `RefCell` or `Mutex` through a `*T`, or through a guard, must live as long as the cell is used (`S0041`). <!-- rule: ref.cell -->
- **Regions in closures**: a closure that took along a container made in a `region` block ends with that block, since the memory of the container does. <!-- rule: ref.region_closure -->
- **Coroutines** (`S0043`): a task keeps its arguments' references until it is waited for or cancelled. Changing what one of them points to before that, or lending it `*mut` to a second task, is an error. Several tasks may share a `*T`. A detached coroutine (`cor f();` or `t.detach()`) and a value sent on a channel hold no references other than to constants; share through `Arc![Mutex![T]]` or send owned values. The references go where the task goes: they end with a call that takes the task and gives back no task, and a collection that a task is put into holds them until it is moved away or destroyed. A function that is given a place with tasks and returns a task of the same type, as `Vec.pop` does, returns one of those: a new task that uses the place itself is an error there (`S0041`). <!-- rule: ref.coroutine -->
- `cor f(args)` starts a coroutine running `f` and returns a `Task![T]` handle; `cor f(args);` as a statement detaches it immediately. <!-- rule: coroutine.spawn -->
- `wait t` is the only way to wait for a task (`t.wait()` is `S0030`). `wait t`, `t.wait_timeout(d)`, `t.cancel()`, and `t.detach()` consume `t` (`S0012` if used again; use `Option.take()` for a task held in a struct field). `wait t?` means `(wait t)?`. `t.wait_timeout(d)` waits for at most the `time.Duration` `d` and gives `Result![T, Task![T]]`, with the running task in `Err`; it needs `import std.time`. Bare `yield;` suspends the current coroutine so other ready coroutines can run. <!-- rule: coroutine.wait -->
- **Groups**: `Task.all(tasks)` waits for every task of a `Vec![Task![T]]` and gives their results as a `Vec![T]`, in the order of the tasks. `Task.race(tasks)` gives the result of the task that ends first; the others are cancelled and have ended when it returns. Racing no task at all stops the program (`RT0015`). Both take the tasks over, so when the coroutine that waits is cancelled, its group is too. They need `import std.collections`. <!-- rule: coroutine.group -->
- `wait` takes a task, and `<-` a channel (`S0013`). <!-- rule: coroutine.value -->
- `Semaphore` and `RwLock` of `std.sync` serve coroutines in the order in which they ask. A `Mutex` that gets free may be taken by a coroutine that is running already, before one that waits; after about a millisecond of waiting, the one that waits longest is served next. A coroutine that takes a `Mutex` twice, or a `RwLock` again while it writes, would wait for itself: the program stops (`RT0023`). So it does when a `WaitGroup` counts below 0 (`RT0024`). <!-- rule: coroutine.lock -->
- **Waiting forever**: coroutines that wait for each other's locks or results in a circle stop the program (`RT0026`), and so does a program in which every coroutine waits and nothing outside, such as the time or a pipe, can wake one. The report lists who waits for what, and where. In a test, detached coroutines that would wait forever after its end are a failure (`RT0027`). A program built with `--race` also stops when it takes locks in different orders (`RT0028`), whether or not they met. <!-- rule: coroutine.deadlock -->
- **Cancelling**: `t.cancel()`, and dropping a task that nobody waited for, ask the task to stop and return when it has ended. The wait that it is in ends at once, also one inside a function that it called, and the tasks that it holds are cancelled in turn. Loops notice it in every round, nested ones too, in functions that can wait and in the function that `cor` starts. All destructors run to their end, and those that wait themselves do so as usual. <!-- rule: coroutine.cancel accept-only -->
- **Taking turns**: every coroutine that is ready gets its turn, with any number of workers. One that yields goes behind the others that are ready, and one that computes for long, or blocks its thread, does not keep them from running. <!-- rule: coroutine.fair accept-only -->
- **`main`** is an ordinary function that may wait for anything that a coroutine may wait for, and its thread runs others meanwhile. The compiler makes it a coroutine when it needs to be one; a program that starts no coroutine has no scheduler and no further threads. <!-- rule: coroutine.main accept-only -->
- **The end of `main`**: when `main` returns, detached tasks that still run are cancelled, and the program waits for their destructors. It does so for at most 5 seconds, so it is not certain that every destructor runs to its end: hold on to the task of anything that must be finished, and wait for it in `main`. When some take over 3 seconds, or the time is over, standard error says how many and which. The exit status stays that of `main`. Ctrl-C and requests to end the program end the wait at once. `process.set_exit_wait` and the environment change the times and how much is told, see [Settings](../memory_and_coroutines.md#settings). It makes no difference whether `main` has waited for anything. <!-- rule: coroutine.main_ends accept-only -->
- A function gives the same result whether it is called or started with `cor`, at every optimisation level. <!-- rule: coroutine.same_result accept-only -->
- **Graphs**: inside a `region r` block, `r.alloc(value)` moves a value into the region and returns a `*T` valid until the region ends, so nodes may point at each other, cycles included. The values are destroyed when the region ends or is reset, newest first. A value whose `drop` could see references (a struct with its own `drop` and reference fields) cannot be given to a region (`S0044`). Links that change after creation go in a `Cell`; lists of neighbours in a `RefCell`, whose `borrow()`/`borrow_mut()` guards stop the program when they conflict (`RT0013`). <!-- rule: region.graph -->
- Values that several owners change belong in a `core.Cell![T]`, which is changed through a `*Cell`. `get` is there for values that can be copied; `replace` takes any value out. Cells and `Rc` belong to one coroutine: passing one, a pointer to one, or a closure or `Any` that holds one, to `cor` or a channel is an error (`S0043`), and so is starting a function with `cor` that returns one, such as the guard of a lock. So is passing on a function value that came as a parameter, since nothing tells what it holds. <!-- rule: share.coroutines --> `Mutex.lock` takes `*Self`, so tasks share a mutex as a `*T`. The same holds for `sync.Atomic![T: Word]`, whose operations each happen as a whole, in one order that all tasks see; `fetch_add` and `fetch_sub` exist for integers and always wrap. <!-- rule: share.atomic --> Containers keep their memory in `RawPtr` fields, which are not references: `Vec![i64]` holds none, `Vec![str]` does. <!-- rule: share.cell -->

---
