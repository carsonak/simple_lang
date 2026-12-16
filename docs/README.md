# simple_lang

simple_lang is a compiled language without a garbage collector. The compiler checks that memory is used safely, that every case is handled, and that no error is overlooked.

- **The guide** teaches the language from the beginning. Each chapter needs only the ones before it.
- **The reference** states every rule, the memory model, and the standard library.
- **[The list of errors](errors/index.md)** explains each code that the compiler or a running program can report, with a wrong and a right example. `slangc explain S0041` prints the same text.
- **Inside the compiler** is for those who want to change it.

Every example in these pages is compiled by the tests, and the output that is shown was printed by the program above it.

[Start with a first program](guide/first_program.md).
