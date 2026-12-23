# The typed program (HIR)

The compiler checks a program in stages. Each stage may rely on what the one before it has checked, and stops what it cannot pass on:

| Stage | Stops | Whose mistake |
| --- | --- | --- |
| Lexer | characters that form no token | the program's, `L` codes |
| Parser | tokens in the wrong shape | the program's, `P` codes |
| Semantic analysis | wrong names and types, moves, references, regions | the program's, `S` codes |
| HIR verifier | a typed program that breaks a rule on this page | the compiler's |
| Code generation | nothing | |
| LLVM verifier | invalid LLVM IR | the compiler's |

Semantic analysis is the last stage that may blame the program. It turns the syntax tree into the HIR (high-level intermediate representation): a tree in which every name is resolved, every type is known, and every conversion, copy and move is written out. Generic functions are gone; there is one function for each set of types that they are used with.

The nodes are declared and described across `include/slang/hir/` (`fwd.hpp`, `types.hpp`, `expressions.hpp`, `statements.hpp`, `items.hpp`, `module.hpp`). `slangc build --emit=hir file.sl` prints them. The printed form is for people: nothing reads it back.

## Rules

`lib/hir/verifier.cpp` checks these rules before code generation, in every build of the compiler. Code generation does not check them again. A broken rule is reported as `error[codegen]: rule T2 of the HIR: ...` and is always a bug in the compiler.

### Types

- **T1**: Every expression, local, parameter, field and payload has a type that a running program can have. No type parameter, untyped literal or error type is left.
- **T2**: A value has exactly the type that its receiver wants. There are three exceptions: a `*mut T` may stand for a `*T`, a `[]mut T` for a `[]T`, and an expression that never ends normally (`never`) for anything. All other conversions are nodes of their own.

### Locals

- **L1**: Locals are numbered from 0 in the order of `HirFunction::locals`, and every reference names one of them.
- **L2**: A local is used only after the statement or pattern that sets it up, inside the block that it belongs to, and is set up once on each path. A declaration without a value starts as zero.
- **L3**: A reference to a local has the type of the local.

### Functions and calls

- **F1**: A function has a body, unless it is `extern "C"` or an intrinsic, which have none.
- **F2**: A call names a function of the module or an operation that code generation makes itself (`println`, names that start with `__slang_`), or calls a value with a function type. A call through an interface (`__slang_interface_call`) names a method of the interface that its first argument points to. A closure names its lifted function.
- **F3**: The number of arguments, their types, and the type of the result are those of the function. The lifted function of a closure takes the environment first, then the parameters, and has one local for each captured value.
- **F4**: A reference to an argument (`HirArgumentRef`) is an argument of a call that is itself an argument, and names an argument of the outer call that is computed before. It is a copy of a value without a destructor, or a read-only pointer to the argument.

### Jumps and values

- **J1**: `break` and `continue` lead to a loop around them, and `yield` to a block, each by label or to the innermost one.
- **J2**: If a construct has a value, every path through it ends in a `yield` with a value or leaves the construct.
- **J3**: Every path through a function with a result ends in a `return` with a value, or never ends.

### Patterns

- **M1**: The arms of a `match` cover every value: one for each variant, or one that takes the rest. An interface arm on a `Union` covers the members that fit. No arm is for a variant that does not exist.
- **M2**: Each name in a pattern says which part of the payload it stands for, and has its type.

### Ownership

- **O1**: When a value with a destructor is handed over (to a variable, an argument, a part of a literal, a result, a channel, a closure), the expression is a fresh value or a move, never just the place where the value is. Otherwise two owners would destroy it. Numbers of any size, channels, function values and `Any` are copied with an explicit `__slang_clone`. A tuple marked `gives_parts` hands over each element once, so there a field is enough.

Moves leave the local without a value. Code generation keeps a flag for a local that is moved on some paths only, so each owned local is destroyed once on every path. The order is in [the specification](specification.md).

### Expressions

- **B1**: No part that a node needs is missing.
- **B2**: The order of evaluation of a call or a struct literal, if it has one, names each part once.
- **E1**: The target of an assignment is a place: a local, a field, an element, or what a pointer leads to.
- **E2**: An operation suits the types of its operands, and its result has the type that follows from them. An index is an integer of a fixed width; a field exists in its struct.
- **E3**: A literal has as many parts as its type, each with the type of that part.
- **E4**: A field of a `packed struct` is never lent, because it has no address.

Values are evaluated in the order that the specification gives: from left to right, and the value of an assignment before its place.
