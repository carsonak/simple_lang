# C++ Coding Style

The C++ code follows a mix of the [LLVM Coding Standards](https://llvm.org/docs/CodingStandards.html) and the [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html):

- Where both say the same, that holds.
- Where they differ, or where this project wants something else, the table below decides.
- What a tool can check, a tool checks. `mise run format` settles the layout, so nobody has to discuss it.

Both agree on 2 spaces and no tabs, namespaces that do not indent, sorted includes, include guards, no exceptions, no `dynamic_cast` or `typeid`, one-argument constructors that are `explicit`, early exits, and no `else` after `return`.

The code is C++23 and uses it: `std::expected`, ranges, concepts, designated initializers, `namespace slang::ast`. Nothing is written in an older way for the sake of older compilers or standards, and clang-tidy points out what has a newer form. Only the headers in `include/slang/runtime/` are C, because they describe the C ABI that compiled programs use.

## What Holds Here

| Subject | Here | From |
| --- | --- | --- |
| Width | 100 columns for code and comments. Prose in comments fills the line, so that it breaks between 90 and 100 | this project; both have 80 |
| Braces | as in Go: the opening one ends the line of the statement, the closing one stands on a line of its own. Only an empty body `{}` and a short lambda in a call stay on one line | this project |
| Blank lines | like the breaks between paragraphs: between definitions, and in a function between its steps, usually in front of the comment that names the next step. None at the start or end of a block, and never two in a row | Google, Linux kernel |
| Doxygen commands | `@brief`, never `\brief` | this project |
| Pointers and references | `char* text`, `const Type& type` | Google |
| Comments behind code | one space before `//` | LLVM |
| `public:`, `private:` | as far left as `class` | LLVM |
| Bodies of one simple statement | no braces, on a line of their own. When one branch of an `if` needs braces, all its branches have them | LLVM, Google |
| Local variables | declared close to where they are used. One that is used all over a scope is declared at the start of that scope | Google; the second part is this project's |
| Order of includes | the file's own header; private headers; `slang/...`; LLVM; the system and `std`. Each group sorted; `mise run format` does it | LLVM |
| `using namespace` | for `slang::...` and `llvm`: in `.cpp` files, and in private headers inside their own namespace. Never `std`, never in `include/` | LLVM, more freely |
| Types, enumerators | `TokenKind::RightParen` | both for types, LLVM for enumerators |
| Variables, parameters, members of a `struct` | `local_slots` | Google |
| Private members | `entries_` | Google |
| Constants | `kMaxDepth` | Google |
| Macros | `SLANG_GUARDED_BY` | Google |
| Functions | `add_imports()` | this project: see below |

**Functions are `snake_case`.** Google writes `AddImports()`, LLVM writes `addImports()`. The names here are those of the C ABI of the runtime (`slang_rt_task_new`), of `std` and of functions in simple_lang itself, so that one thing has one name everywhere.

## What the Tools Check

| Command | Checks | Configuration |
| --- | --- | --- |
| `mise run format` | Formats all files, or the ones named. `mise run format:check` only tells | the table below |
| `mise run lint` | Mistakes, wrong names, and unnecessary work, with clang-tidy: in the sources that differ from `main`, the files named, or with `--all` everything. [ctcache](https://github.com/matus-chochlik/ctcache) keeps its answers in `~/.cache/simple_lang/lint`, so it only looks again at sources where something it reads has changed; `CTCACHE_DISABLE=1` looks at all of them | `.clang-tidy` |
| `mise run lint:files` | Mistakes in everything that is not C++: scripts, the GitHub workflow, JSON and TOML, Markdown; also blanks at line ends, conflict markers, and folders of somebody's own computer | the table below |
| `mise run docs` | That everything in the C++ code is documented | `Doxyfile` |
| `mise run ci` | All of this, and the [short tests](building_and_checks.md#compilers-and-checks), as on GitHub; `PARTS="style files docs" mise run ci` takes half a minute | `scripts/verify.sh` |

| Files | Format | Mistakes | Rules |
| --- | --- | --- | --- |
| C++ | clang-format | clang-tidy | `.clang-format`, `.clang-tidy` |
| Shell | shfmt | shellcheck | `.editorconfig`, `.shellcheckrc` |
| Python | ruff; `scripts/blank_lines.py` for a blank line after each block | ruff | `ruff.toml` |
| CMake | gersemi | | `.gersemirc` |
| TOML | taplo | taplo | `.taplo.toml` |
| Markdown | | markdownlint | `.markdownlint-cli2.yaml` |
| GitHub workflows | | actionlint | `.github/actionlint.yaml` |
| Go and Rust benchmarks | gofmt, rustfmt | go vet | those of the languages |

`mise install` brings the right versions of these tools, except Go and Rust; another version of a formatter formats differently. Where a tool is missing its check is skipped and says so. `mise run ci` fails instead, so that nothing is left out unnoticed.

`scripts/test_checks.sh` plants one mistake for each check and expects it to be found. A new check gets a line there.

A finding that is wrong is silenced at its line, with the check and the reason: `// NOLINT(modernize-loop-convert): the list grows in the loop`. A check that is mostly wrong here is turned off in `.clang-tidy`.

`git blame` skips the commits that only changed the layout after `git config blame.ignoreRevsFile .git-blame-ignore-revs`. GitHub does so by itself.

## How Code Is Divided

Split by meaning, not by length. A file, a class or a function has one task, and whoever changes that task finds everything about it there and nothing else.

- What has clearly separate parts is split along them, **also when it is short**: reading and caching a file are two functions, however few lines both have.
- What belongs together stays together, also when it is long: a `switch` with one case for each kind of token gains nothing from being cut.
- The parts get names that say what they do. If a good name is hard to find, the cut is in the wrong place.
- A change should make as few other files compile again as possible, so headers include only what they need.

`scripts/check_code_shape.py` lists the longest files, functions and classes. That is a list of places worth a look, not a rule: about 200 lines of code or 40 KB often mean that something does more than one thing. Never cut something only to get below a number.

## Comments

See [Code documentation](building_and_checks.md#code-documentation-doxygen---wdocumentation) for what has to be documented. Comments say what the code cannot: why it is so, what was rejected, and what a caller has to know.
