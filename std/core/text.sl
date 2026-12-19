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
        const bytes = self.text as []u8;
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
        const bytes = self.text as []u8;
        const follow: usize = if first < 0xE0 { yield 1; } else if first < 0xF0 { yield 2; } else { yield 3; };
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

/// What `s.is_char_boundary(i)` calls: whether a character starts at byte `i`,
/// or `i` is the end.
fun text_is_boundary(text: str, i: usize) -> bool {
    if i == 0 or i == text.len() {
        return true;
    }
    if i > text.len() {
        return false;
    }
    // A byte that continues a character is 0b10xxxxxx.
    return ((text as []u8)[i] & 0xC0) != 0x80;
}

/// What `s.char_start(i)` calls: the start of the character that holds byte
/// `i`, or the end when `i` is past it.
fun text_char_start(text: str, i: usize) -> usize {
    var at = if i > text.len() { yield text.len(); } else { yield i; };
    for not text_is_boundary(text, at) {
        at -= 1;
    }
    return at;
}

/// What `s.get(from, to)` calls: the bytes `from..to` when both are the
/// edges of characters, and nothing otherwise.
fun text_get(text: str, from: usize, to: usize) -> Option![str] {
    if from > to or to > text.len() or not text_is_boundary(text, from) or
            not text_is_boundary(text, to) {
        return Option![str].None;
    }
    return Option![str].Some(text[from..to]);
}

/// Why text is not a whole number: `s.to_i64()` and `s.to_u64()` say it.
pub enum ParseIntError {
    /// The text is empty, or only a sign.
    Empty,
    /// A character other than a digit, after an optional sign.
    InvalidDigit,
    /// The number does not fit the type.
    OutOfRange,
}

/// What `s.to_i64()` calls: the decimal number in `text`, with an optional
/// `+` or `-`, and nothing else around it.
fun text_to_i64(text: str) -> Result![i64, ParseIntError] {
    const b = text as []u8;
    var i: usize = 0;
    const negative = b.len() > 0 and b[0] == 45;
    if b.len() > 0 and (b[0] == 45 or b[0] == 43) {
        i = 1;
    }
    if i == b.len() {
        return Result.Err(ParseIntError.Empty);
    }
    // Below zero there is room for the smallest i64.
    var acc: i64 = 0;
    for i < b.len() {
        const d = b[i];
        if d < 48 or d > 57 {
            return Result.Err(ParseIntError.InvalidDigit);
        }
        acc = match acc.checked_mul(10) {
            Option.Some(v) => match v.checked_sub((d - 48) as i64) {
                Option.Some(w) => w,
                Option.None => { return Result.Err(ParseIntError.OutOfRange); },
            },
            Option.None => { return Result.Err(ParseIntError.OutOfRange); },
        };
        i += 1;
    }
    if negative {
        return Result.Ok(acc);
    }
    return match acc.checked_neg() {
        Option.Some(v) => Result.Ok(v),
        Option.None => Result.Err(ParseIntError.OutOfRange),
    };
}

/// What `s.to_u64()` calls: the decimal number in `text`, with an optional
/// `+`, and nothing else around it.
fun text_to_u64(text: str) -> Result![u64, ParseIntError] {
    const b = text as []u8;
    var i: usize = 0;
    if b.len() > 0 and b[0] == 43 {
        i = 1;
    }
    if i == b.len() {
        return Result.Err(ParseIntError.Empty);
    }
    var acc: u64 = 0;
    for i < b.len() {
        const d = b[i];
        if d < 48 or d > 57 {
            return Result.Err(ParseIntError.InvalidDigit);
        }
        acc = match acc.checked_mul(10) {
            Option.Some(v) => match v.checked_add((d - 48) as u64) {
                Option.Some(w) => w,
                Option.None => { return Result.Err(ParseIntError.OutOfRange); },
            },
            Option.None => { return Result.Err(ParseIntError.OutOfRange); },
        };
        i += 1;
    }
    return Result.Ok(acc);
}
