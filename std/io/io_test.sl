/// @file std/io/io_test.sl
/// @brief Tests of the readers and writers that work in memory.

import std.core;

@[test]
fun lines_are_read_without_their_ending() -> core.Result![(), IoError] {
    // The buffer is smaller than the lines.
    var r = BufReader![Cursor](Cursor("one\r\n\nthree and more".as_bytes()), 4);
    var line = String();
    assert(r.read_line(line.&mut)? and line == "one");
    line.clear();
    assert(r.read_line(line.&mut)? and line == "");
    line.clear();
    assert(r.read_line(line.&mut)? and line == "three and more");
    line.clear();
    assert(not r.read_line(line.&mut)? and line == "");
    return core.Result.Ok(());
}

@[test]
fun bytes_can_be_seen_before_they_are_read() -> core.Result![(), IoError] {
    var r = BufReader![Cursor](Cursor("ab".as_bytes()), 1);
    assert(r.peek_byte()? == 97);
    assert(r.read_byte()? == 97);
    assert(r.read_byte()? == 98);
    assert(r.read_byte()? == -1);
    return core.Result.Ok(());
}

@[test]
fun a_cursor_seeks_inside_its_data() -> core.Result![(), IoError] {
    var c = Cursor("abcdef".as_bytes());
    assert(c.seek(SeekFrom.End(-2))? == 4);
    assert(c.seek(SeekFrom.Current(-1))? == 3);
    assert(c.seek(SeekFrom.Start(1))? == 1 and c.position() == 1);
    assert(c.seek(SeekFrom.Current(-5)).is_err());
    return core.Result.Ok(());
}
