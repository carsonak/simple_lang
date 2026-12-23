# Command-Line Interface (`slangc`)

`slangc` follows the [Command Line Interface Guidelines](https://clig.dev), POSIX utility conventions, and GNU coding standards:

- **A command is an action** (`run`, `build`, `check`, `test`, `explain`, `repl`, `cache`, `help`). Options change how it is done, and the arguments after it are all of one kind: files, paths, or codes. A choice between kinds of output is an option (`build --emit=ir`), never a second word.
- **Options** are `--name`, with a value as `--name=value` or `--name value`; `-o <path>`, `-g`, `-O0` to `-O3`, and `-h` are the short forms. An option given to a command that does not take it is an error naming the commands that accept it.
- **Help**: `slangc help`, `-h`, and `--help` work everywhere; `slangc help build` and `slangc build --help` show the options of one command. `slangc --version` prints the version. Help lines fit 80 columns.
- **Mistakes** suggest the nearest command or option (`did you mean 'build'?`). A retired spelling (`dump ir`, `--emit-obj`) fails loudly and names its replacement.
- **Streams and status**: generated output goes to standard output, diagnostics to standard error; a file named `-` reads standard input. Exit status is `0` on success and `1` on error, or the program's exit status for `run`.

All commands and options are described once in `lib/driver/command_table.hpp`; the parser, help text, and suggestions are derived from those tables.
