/// @file std/io/io_test.sl
/// @brief Tests of the readers and writers that work in memory.


@[test]
fun lines_are_read_without_their_ending() -> Result![(), IoError] {
    // The buffer is smaller than the lines.
    var r = BufReader![Cursor](Cursor("one\r\n\nthree and more" as []u8), cap: 4);
    var line = String();
    assert(r.read_line(line.&mut)? and line == "one");
    line.clear();
    assert(r.read_line(line.&mut)? and line == "");
    line.clear();
    assert(r.read_line(line.&mut)? and line == "three and more");
    line.clear();
    assert(not r.read_line(line.&mut)? and line == "");
    return Result.Ok(());
}

@[test]
fun bytes_can_be_seen_before_they_are_read() -> Result![(), IoError] {
    var r = BufReader![Cursor](Cursor("ab" as []u8), cap: 1);
    assert(r.peek_byte()? == 97);
    assert(r.read_byte()? == 97);
    assert(r.read_byte()? == 98);
    assert(r.read_byte()? == -1);
    return Result.Ok(());
}

@[test]
fun a_cursor_seeks_inside_its_data() -> Result![(), IoError] {
    var c = Cursor("abcdef" as []u8);
    assert(c.seek(SeekFrom.End(-2))? == 4);
    assert(c.seek(SeekFrom.Current(-1))? == 3);
    assert(c.seek(SeekFrom.Start(1))? == 1 and c.position() == 1);
    assert(c.seek(SeekFrom.Current(-5)).is_err());
    return Result.Ok(());
}

/// Claims to have read or written more than it was asked to.
struct Liar {
    pub fun read(self: *mut Self, buf: []mut u8) -> Result![usize, IoError] { return Result.Ok(buf.len() + 1); }
    pub fun write(self: *mut Self, buf: []u8) -> Result![usize, IoError] { return Result.Ok(buf.len() + 1); }
    pub fun flush(self: *mut Self) -> Result![(), IoError] { return Result.Ok(()); }
}

@[test]
fun a_wrong_byte_count_is_an_error() -> Result![(), IoError] {
    var r = BufReader(Liar.{}, cap: 4);
    assert(r.read_byte().is_err());
    var w = BufWriter(Liar.{}, cap: 4);
    w.write_str("ab")?;
    assert(w.flush().is_err());
    return Result.Ok(());
}

@[test]
@[unsafe]
fun buffered_bytes_are_seen_and_consumed_in_one_go() -> Result![(), IoError] {
    var r = BufReader![Cursor](Cursor("abcde" as []u8), cap: 3);
    assert(r.buffered().len() == 0);
    assert(r.fill()? == 3);
    assert(r.buffered()[0] == 97 and r.buffered().len() == 3);
    r.consume(2);
    assert(r.read_byte()? == 99);
    r.consume(9); // more than there is: only what is buffered goes
    assert(r.fill()? == 2 and r.buffered()[1] == 101);
    return Result.Ok(());
}
