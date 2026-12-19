/// @file std/fs/fs_test.sl
/// @brief Tests of memory-mapped files.

import std.io;

/// The bytes of the file at `path`, read through a mapping.
@[unsafe]
fun mapped(path: str) -> Result![(usize, u8), io.IoError] {
    const m = Mapping.open(path)?;
    const bytes = m.bytes();
    const last = if bytes.len() == 0 { yield 0; } else { yield bytes[bytes.len() - 1]; };
    return Result![(usize, u8), io.IoError].Ok((bytes.len(), last));
}

@[test]
fun a_mapping_reads_the_whole_file() -> Result![(), io.IoError] {
    const path = "slang_fs_test_map.bin";
    var data: [10000]u8;
    for i <- 0..10000 { data[i] = (i % 251) as u8; }
    write_all(path, data[..])?;
    const (n, last) = mapped(path)?;
    remove(path)?;
    assert(n == 10000);
    assert(last == (9999 % 251) as u8);
    return Result![(), io.IoError].Ok(());
}

@[test]
fun an_empty_file_maps_to_no_bytes() -> Result![(), io.IoError] {
    const path = "slang_fs_test_empty.bin";
    write_all(path, ""  as []u8)?;
    const (n, _) = mapped(path)?;
    remove(path)?;
    assert(n == 0);
    return Result![(), io.IoError].Ok(());
}

@[test]
fun a_missing_file_is_an_error() {
    const found = match mapped("slang_fs_test_no_such_file") {
        Ok(_) => true,
        Err(_) => false,
    };
    assert(not found);
}
