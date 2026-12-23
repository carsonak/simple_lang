/// @file std/testing/testing.sl
/// @brief What tests need besides `assert` and `check`.

extern "C" fun slang_rt_test_directory(out: *mut str);

/// A directory of this test's own, empty at first. `slangc test` removes it with
/// everything in it when the test has ended, also when it stopped or ran too long.
/// Every call in one test gives the same path.
///
/// ```slang test
/// import std.fs;
/// import std.testing;
///
/// @[test]
/// fun a_file_can_be_read_back() {
///     const path = f"{testing.temp_dir()}/note.txt";
///     assert(fs.write_all(path as str, b"hello").is_ok());
///     check(fs.read_all(path as str).is_ok());
/// }
/// ```
@[unsafe]
pub fun temp_dir() -> str {
    var path = "";
    slang_rt_test_directory(path.&mut);
    if path.len() == 0 {
        panic("testing.temp_dir() needs 'slangc test', and a system that lets it make directories");
    }
    return path;
}
