/// Text as bytes and as characters: `str.from_utf8` and what `for c <- text` goes
/// through.

extern "C" fun slang_rt_utf8_prefix(ptr: RawPtr, len: i64) -> i64;

/// Says where bytes stop being text.
pub struct Utf8Error {
    /// Number of bytes before the first one that does not belong to a character.
    pub at: usize;

    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"byte {self.at} is not UTF-8" as str);
    }
}

/// What `str.from_utf8(bytes)` calls. Copies nothing.
@[unsafe]
fun text_of(bytes: []u8) -> Result![str, Utf8Error] {
    const good = slang_rt_utf8_prefix(slice_ptr(bytes), bytes.len() as i64) as usize;
    if good < bytes.len() {
        return Result![str, Utf8Error].Err(Utf8Error.{ at: good });
    }
    return Result![str, Utf8Error].Ok(str_from_raw(slice_ptr(bytes), good));
}

/// The characters of a text: what `for c <- text` goes through.
pub struct Chars {
    text: str;
    at: usize;

    /// What the loop calls.
    fun over(text: str) -> Self { return Chars.{ text: text, at: 0 }; }

    @[inline]
    @[unsafe]
    pub fun next(self: *mut Self) -> Option![char] {
        const bytes = self.text.as_bytes();
        if self.at >= bytes.len() {
            return Option![char].None;
        }
        const first = bytes[self.at] as u32;
        self.at += 1;
        if first < 0x80 {
            return Option![char].Some(first as char);
        }
        return Option![char].Some(self.rest_of(first));
    }

    /// The character of several bytes that starts with `first`. A `str` is
    /// always UTF-8, so its other bytes are there.
    fun rest_of(self: *mut Self, first: u32) -> char {
        const bytes = self.text.as_bytes();
        const follow: usize = if first < 0xE0 { yield 1; } elif first < 0xF0 { yield 2; } else { yield 3; };
        var code = first & (0x3F as u32 >> follow as u32);
        for _ <- 0..follow {
            code = code << 6 | (bytes[self.at] as u32 & 0x3F);
            self.at += 1;
        }
        return code as char;
    }
}

/// The characters of a text with the position of their first byte: what
/// `for i, c <- text` goes through.
pub struct CharPlaces {
    chars: Chars;

    /// What the loop calls.
    fun over(text: str) -> Self { return CharPlaces.{ chars: Chars.over(text) }; }

    @[inline]
    pub fun next(self: *mut Self) -> Option![(usize, char)] {
        const at = self.chars.at;
        return match self.chars.next() {
            Option.Some(c) => Option![(usize, char)].Some((at, c)),
            Option.None => Option![(usize, char)].None,
        };
    }
}
