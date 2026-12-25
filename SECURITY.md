# Security

## Reporting a problem

Please do not open a public issue for a security problem. Use **Report a vulnerability** on the [Security page](https://github.com/carsonak/simple_lang/security) of the repository: only the maintainers can read it.

Helpful in a report:

- the smallest program that shows the problem
- the output of `slangc --version`, the system, and the options you used
- what happens, and what you expected

## What counts

- A program without `@[unsafe]` that reads or writes memory it does not own, or has a data race
- A program that behaves differently from what its source says, such as a check that the compiler leaves out
- Input that makes the standard library read or write outside its memory, or run without end
- A mistake in `std.crypto`
- Source text that makes `slangc` run code or change files other than its own output

A compiler that stops with an error or crashes on odd source text is an ordinary bug: please open an issue.

## Versions

There are no releases yet. Fixes go to `main`.
