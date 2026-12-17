/// @file std/testing/testing_test.sl
/// @brief Tests of `check` and of the directory of a test.

import std.fs;
import std.io;

@[test]
fun the_directory_is_empty_and_stays_the_same() -> Result![(), str] {
    const path = f"{temp_dir()}/a.txt";
    check(fs.read_text(path as str).is_err());
    fs.write_all(path as str, b"a").map_err(fun(e: io.IoError) -> str { return "cannot write"; })?;
    check(temp_dir() == temp_dir());
    check(fs.read_text(path as str).is_ok());
    return Result.Ok(());
}

@[test]
fun a_check_makes_its_message_only_when_it_fails() {
    var made = 0;
    const note = fun[made.&mut]() -> str { made.* += 1; return "made"; };
    check(1 + 1 == 2, msg: note());
    check(made == 0);
}
