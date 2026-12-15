/// @file std/json/json.sl
/// @brief JSON (RFC 8259): JsonValue documents, streaming JsonReader and JsonWriter, and encoding of any value.

import std.core;
import std.collections;
import std.io;

extern "C" fun slang_rt_mem_copy(dst: *mut u8, src: *u8, n: i64);
extern "C" fun slang_rt_bigint_from_decimal(text: *u8, len: i64) -> bigint;
extern "C" fun slang_rt_bigint_to_decimal(value: bigint, buf: *mut u8, cap: i64) -> i64;
extern "C" fun slang_rt_parse_f64(text: *u8, len: i64, out: *mut f64) -> i32;
extern "C" fun slang_rt_format_f64(value: f64, buf: *mut u8) -> i64;
extern "C" fun slang_rt_utf8_valid(ptr: *u8, len: i64) -> i32;

pub enum JsonErrorKind {
    /// A character that does not fit the grammar at this point.
    UnexpectedChar,
    /// The input ended inside a value.
    UnexpectedEof,
    /// Something other than `true`, `false`, or `null`.
    InvalidLiteral,
    /// For example `01`, `1.`, or `-`.
    InvalidNumber,
    /// A fraction or exponent form too large for `f64`.
    NumberOutOfRange,
    /// An unescaped control character in a string.
    ControlChar,
    /// An unknown escape, or half of a surrogate pair.
    InvalidEscape,
    InvalidUtf8,
    /// Nested deeper than `JsonReader.max_depth`.
    TooDeep,
    /// Something follows the top-level value.
    TrailingData,
    /// `parse` and `encode` allocate in the active region, and there is none.
    Io(io.IoError),
}

pub struct JsonError {
    kind: JsonErrorKind;
    /// Byte offset in the input.
    pos: usize;
}

/// One step of a document. A `Key` or `Str` points into the reader and is only
/// valid until the next call of `next_token`.
pub enum JsonToken {
    BeginObject,
    EndObject,
    BeginArray,
    EndArray,
    Key(str),
    Str(str),
    Int(i64),
    /// An integer outside the range of `i64`.
    BigInt(bigint),
    Float(f64),
    Bool(bool),
    Null,
    /// The document is complete.
    Eof,
}

// What JsonReader accepts next.
const READ_VALUE: u8 = 0;
const READ_VALUE_OR_END: u8 = 1;
const READ_KEY: u8 = 2;
const READ_KEY_OR_END: u8 = 3;
const READ_COMMA_OR_END: u8 = 4;

// Kinds of open containers in JsonReader.open.
const IN_ARRAY: u8 = 0;
const IN_OBJECT: u8 = 1;

/// Reads one JSON document token by token, in constant memory apart from the
/// longest string and the nesting. The source may return any number of bytes per
/// read. After an error the reader must not be used any further.
pub struct JsonReader![R: io.Reader] {
    input: io.BufReader![R];
    /// Bytes of the current string or number.
    text: collections.ByteBuf;
    open: collections.Vec![u8];
    expect: u8;
    pos: usize;
    max_depth: usize;

    pub fun new(source: R, max_depth: usize = 512) -> Self {
        return JsonReader![R].{
            input: io.BufReader(move source),
            text: collections.ByteBuf(64),
            open: collections.Vec![u8](),
            expect: READ_VALUE,
            pos: 0,
            max_depth: max_depth,
        };
    }

    fun error(self: *Self, kind: JsonErrorKind) -> JsonError {
        return JsonError.{ kind: kind, pos: self.pos };
    }

    /// Next byte, or `-1` at the end of the input.
    fun peek(self: *mut Self) -> core.Result![i32, JsonError] {
        return match self.input.peek_byte() {
            core.Result.Ok(b) => core.Result![i32, JsonError].Ok(b),
            core.Result.Err(e) => core.Result![i32, JsonError].Err(self.error(JsonErrorKind.Io(e))),
        };
    }

    fun skip(self: *mut Self) {
        self.input.pos += 1;
        self.pos += 1;
    }

    /// Consumes the next byte, which must exist.
    fun take(self: *mut Self) -> core.Result![u8, JsonError] {
        const b = self.peek()?;
        if b < 0 {
            return core.Result.Err(self.error(JsonErrorKind.UnexpectedEof));
        }
        self.skip();
        return core.Result.Ok(b as u8);
    }

    fun unexpected(self: *Self, b: i32) -> JsonError {
        return self.error(if b < 0 { yield JsonErrorKind.UnexpectedEof; } else { yield JsonErrorKind.UnexpectedChar; });
    }

    /// Skips whitespace and returns the byte after it.
    fun peek_token(self: *mut Self) -> core.Result![i32, JsonError] {
        var b = self.peek()?;
        for b == 32 or b == 10 or b == 13 or b == 9 {
            self.skip();
            b = self.peek()?;
        }
        return core.Result.Ok(b);
    }

    pub fun next_token(self: *mut Self) -> core.Result![JsonToken, JsonError] {
        var b = self.peek_token()?;
        if self.expect == READ_COMMA_OR_END {
            const depth = self.open.len();
            if depth == 0 {
                if b < 0 {
                    return core.Result.Ok(JsonToken.Eof);
                }
                return core.Result.Err(self.error(JsonErrorKind.TrailingData));
            }
            if b != 44 {
                return self.close(b);
            }
            self.skip();
            self.expect = if self.open.get_unchecked(depth - 1).* == IN_OBJECT { yield READ_KEY; } else { yield READ_VALUE; };
            b = self.peek_token()?;
        }
        if self.expect == READ_KEY or self.expect == READ_KEY_OR_END {
            if b != 34 {
                if self.expect == READ_KEY_OR_END {
                    return self.close(b);
                }
                return core.Result.Err(self.unexpected(b));
            }
            self.read_string()?;
            const colon = self.peek_token()?;
            if colon != 58 {
                return core.Result.Err(self.unexpected(colon));
            }
            self.skip();
            self.expect = READ_VALUE;
            return core.Result.Ok(JsonToken.Key(self.text.as_str()));
        }
        if b == 93 and self.expect == READ_VALUE_OR_END {
            return self.close(b);
        }
        return self.read_value(b);
    }

    /// Ends the innermost container, whose closing bracket `b` must be.
    fun close(self: *mut Self, b: i32) -> core.Result![JsonToken, JsonError] {
        const in_object = self.open.get_unchecked(self.open.len() - 1).* == IN_OBJECT;
        const closing: i32 = if in_object { yield 125; } else { yield 93; };
        if b != closing {
            return core.Result.Err(self.unexpected(b));
        }
        self.skip();
        self.open.pop();
        self.expect = READ_COMMA_OR_END;
        return core.Result.Ok(if in_object { yield JsonToken.EndObject; } else { yield JsonToken.EndArray; });
    }

    fun read_value(self: *mut Self, b: i32) -> core.Result![JsonToken, JsonError] {
        if b == 123 or b == 91 {
            if self.open.len() >= self.max_depth {
                return core.Result.Err(self.error(JsonErrorKind.TooDeep));
            }
            self.skip();
            if b == 123 {
                self.open.push(IN_OBJECT);
                self.expect = READ_KEY_OR_END;
                return core.Result.Ok(JsonToken.BeginObject);
            }
            self.open.push(IN_ARRAY);
            self.expect = READ_VALUE_OR_END;
            return core.Result.Ok(JsonToken.BeginArray);
        }
        self.expect = READ_COMMA_OR_END;
        if b == 34 {
            self.read_string()?;
            return core.Result.Ok(JsonToken.Str(self.text.as_str()));
        }
        if b == 45 or (b >= 48 and b <= 57) {
            return self.read_number();
        }
        if b == 116 {
            self.read_literal("true")?;
            return core.Result.Ok(JsonToken.Bool(true));
        }
        if b == 102 {
            self.read_literal("false")?;
            return core.Result.Ok(JsonToken.Bool(false));
        }
        if b == 110 {
            self.read_literal("null")?;
            return core.Result.Ok(JsonToken.Null);
        }
        return core.Result.Err(self.unexpected(b));
    }

    fun read_literal(self: *mut Self, word: str) -> core.Result![(), JsonError] {
        const bytes = word.as_bytes();
        for var i: usize = 0; i < bytes.len(); i += 1 {
            const b = self.peek()?;
            if b != (bytes[i] as i32) {
                return core.Result.Err(self.error(JsonErrorKind.InvalidLiteral));
            }
            self.skip();
        }
        return core.Result.Ok(());
    }

    /// Appends digits to the text; there must be at least one.
    fun read_digits(self: *mut Self) -> core.Result![(), JsonError] {
        var b = self.peek()?;
        if b < 48 or b > 57 {
            return core.Result.Err(self.error(JsonErrorKind.InvalidNumber));
        }
        for b >= 48 and b <= 57 {
            self.text.push_byte(b as u8);
            self.skip();
            b = self.peek()?;
        }
        return core.Result.Ok(());
    }

    @[unsafe]
    fun read_number(self: *mut Self) -> core.Result![JsonToken, JsonError] {
        self.text.clear();
        var b = self.peek()?;
        const negative = b == 45;
        if negative {
            self.text.push_byte(45);
            self.skip();
            b = self.peek()?;
        }
        const first = self.text.len();
        self.read_digits()?;
        if b == 48 and self.text.len() > first + 1 {
            return core.Result.Err(self.error(JsonErrorKind.InvalidNumber));
        }
        var is_int = true;
        b = self.peek()?;
        if b == 46 {
            is_int = false;
            self.text.push_byte(46);
            self.skip();
            self.read_digits()?;
            b = self.peek()?;
        }
        if b == 101 or b == 69 {
            is_int = false;
            self.text.push_byte(101);
            self.skip();
            b = self.peek()?;
            if b == 43 or b == 45 {
                self.text.push_byte(b as u8);
                self.skip();
            }
            self.read_digits()?;
        }

        const bytes = self.text.as_bytes();
        if not is_int {
            var value: f64 = 0.0;
            if slang_rt_parse_f64(slice_ptr(bytes), bytes.len() as i64, value.&mut) == 0 {
                return core.Result.Err(self.error(JsonErrorKind.NumberOutOfRange));
            }
            return core.Result.Ok(JsonToken.Float(value));
        }
        // Accumulate below zero: that side has room for the smallest i64.
        var acc: i64 = 0;
        for var i = first; i < bytes.len(); i += 1 {
            const digit = (bytes[i] - 48) as i64;
            if acc < (-9223372036854775807 - 1 + digit) / 10 {
                return core.Result.Ok(JsonToken.BigInt(slang_rt_bigint_from_decimal(slice_ptr(bytes), bytes.len() as i64)));
            }
            acc = acc * 10 - digit;
        }
        if negative {
            return core.Result.Ok(JsonToken.Int(acc));
        }
        if acc < -9223372036854775807 {
            return core.Result.Ok(JsonToken.BigInt(slang_rt_bigint_from_decimal(slice_ptr(bytes), bytes.len() as i64)));
        }
        return core.Result.Ok(JsonToken.Int(-acc));
    }

    /// Reads a string, opening quote included, into `text`.
    @[unsafe]
    fun read_string(self: *mut Self) -> core.Result![(), JsonError] {
        self.text.clear();
        self.skip();
        for {
            const c = self.take()?;
            if c == 34 {
                break;
            }
            if c == 92 {
                self.read_escape()?;
            } elif c < 32 {
                return core.Result.Err(self.error(JsonErrorKind.ControlChar));
            } else {
                self.text.push_byte(c);
            }
        }
        const bytes = self.text.as_bytes();
        if slang_rt_utf8_valid(slice_ptr(bytes), bytes.len() as i64) == 0 {
            return core.Result.Err(self.error(JsonErrorKind.InvalidUtf8));
        }
        return core.Result.Ok(());
    }

    /// Reads what follows a backslash.
    fun read_escape(self: *mut Self) -> core.Result![(), JsonError] {
        const c = self.take()?;
        if c == 117 {
            return self.read_unicode_escape();
        }
        const plain: u8 = match c {
            34 => 34,
            92 => 92,
            47 => 47,
            98 => 8,
            102 => 12,
            110 => 10,
            114 => 13,
            116 => 9,
            _ => 0,
        };
        if plain == 0 {
            return core.Result.Err(self.error(JsonErrorKind.InvalidEscape));
        }
        self.text.push_byte(plain);
        return core.Result.Ok(());
    }

    fun read_hex4(self: *mut Self) -> core.Result![u32, JsonError] {
        var value: u32 = 0;
        for var i = 0; i < 4; i += 1 {
            const c = self.take()? as u32;
            var digit: u32 = 16;
            if c >= 48 and c <= 57 { digit = c - 48; }
            elif c >= 97 and c <= 102 { digit = c - 87; }
            elif c >= 65 and c <= 70 { digit = c - 55; }
            if digit == 16 {
                return core.Result.Err(self.error(JsonErrorKind.InvalidEscape));
            }
            value = value * 16 + digit;
        }
        return core.Result.Ok(value);
    }

    fun read_unicode_escape(self: *mut Self) -> core.Result![(), JsonError] {
        var cp = self.read_hex4()?;
        if cp >= 0xD800 and cp <= 0xDFFF {
            // Characters past U+FFFF are written as a high and a low surrogate.
            var low: u32 = 0;
            if cp < 0xDC00 and self.take()? == 92 and self.take()? == 117 {
                low = self.read_hex4()?;
            }
            if low < 0xDC00 or low > 0xDFFF {
                return core.Result.Err(self.error(JsonErrorKind.InvalidEscape));
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        }
        if cp < 0x80 {
            self.text.push_byte(cp as u8);
            return core.Result.Ok(());
        }
        if cp < 0x800 {
            self.text.push_byte((0xC0 | (cp >> 6)) as u8);
        } else {
            if cp < 0x10000 {
                self.text.push_byte((0xE0 | (cp >> 12)) as u8);
            } else {
                self.text.push_byte((0xF0 | (cp >> 18)) as u8);
                self.text.push_byte((0x80 | ((cp >> 12) & 63)) as u8);
            }
            self.text.push_byte((0x80 | ((cp >> 6) & 63)) as u8);
        }
        self.text.push_byte((0x80 | (cp & 63)) as u8);
        return core.Result.Ok(());
    }
}

/// A JSON document or part of one. It owns its strings, arrays, and objects;
/// parsed inside a region block, they live in that region.
pub enum JsonValue {
    Null,
    Bool(bool),
    Int(i64),
    BigInt(bigint),
    Float(f64),
    Str(String),
    Array(collections.Vec![JsonValue]),
    Object(collections.HashMap![String, JsonValue]),

    pub fun is_null(self: *Self) -> bool {
        return match self.* { JsonValue.Null => true, _ => false, };
    }

    pub fun as_bool(self: *Self) -> core.Option![bool] {
        return match self.* { JsonValue.Bool(b) => core.Option![bool].Some(b), _ => core.Option![bool].None, };
    }

    pub fun as_i64(self: *Self) -> core.Option![i64] {
        return match self.* { JsonValue.Int(n) => core.Option![i64].Some(n), _ => core.Option![i64].None, };
    }

    /// Any integer, whatever its size.
    pub fun as_bigint(self: *Self) -> core.Option![bigint] {
        return match self.* {
            JsonValue.Int(n) => core.Option![bigint].Some(n as bigint),
            JsonValue.BigInt(n) => core.Option![bigint].Some(n),
            _ => core.Option![bigint].None,
        };
    }

    /// A float, or an integer that was written without a fraction.
    pub fun as_f64(self: *Self) -> core.Option![f64] {
        return match self.* {
            JsonValue.Float(x) => core.Option![f64].Some(x),
            JsonValue.Int(n) => core.Option![f64].Some(n as f64),
            _ => core.Option![f64].None,
        };
    }

    pub fun as_str(self: *Self) -> core.Option![str] {
        return match self.* { JsonValue.Str(s) => core.Option![str].Some(s), _ => core.Option![str].None, };
    }

    pub fun as_array(self: *Self) -> core.Option![*collections.Vec![JsonValue]] {
        return match self.* {
            JsonValue.Array(a) => core.Option![*collections.Vec![JsonValue]].Some(a.&),
            _ => core.Option![*collections.Vec![JsonValue]].None,
        };
    }

    pub fun as_object(self: *Self) -> core.Option![*collections.HashMap![String, JsonValue]] {
        return match self.* {
            JsonValue.Object(o) => core.Option![*collections.HashMap![String, JsonValue]].Some(o.&),
            _ => core.Option![*collections.HashMap![String, JsonValue]].None,
        };
    }

    /// Member `key` of an object; `None` for anything else.
    pub fun get(self: *Self, key: str) -> core.Option![*JsonValue] {
        return match self.* { JsonValue.Object(o) => o.get(String(key)), _ => core.Option![*JsonValue].None, };
    }

    /// Element `idx` of an array; `None` for anything else.
    pub fun at(self: *Self, idx: usize) -> core.Option![*JsonValue] {
        return match self.* { JsonValue.Array(a) => a.get(idx), _ => core.Option![*JsonValue].None, };
    }
}

/// The start of a value: a whole scalar, or the token that opens a container.
/// Unlike a `JsonToken` it holds no view of the reader's buffer, so the reader
/// can go on while it is kept.
enum Start {
    Value(JsonValue),
    Array,
    Object,
    Other,
}

fun start_of(tok: JsonToken) -> Start {
    return match move tok {
        JsonToken.Null => Start.Value(JsonValue.Null),
        JsonToken.Bool(b) => Start.Value(JsonValue.Bool(b)),
        JsonToken.Int(n) => Start.Value(JsonValue.Int(n)),
        JsonToken.BigInt(n) => Start.Value(JsonValue.BigInt(move n)),
        JsonToken.Float(x) => Start.Value(JsonValue.Float(x)),
        JsonToken.Str(s) => Start.Value(JsonValue.Str(String(s))),
        JsonToken.BeginArray => Start.Array,
        JsonToken.BeginObject => Start.Object,
        _ => Start.Other,
    };
}

/// Builds the value that starts with `first`. Recursion is bounded by the
/// nesting limit of the reader.
fun build![R: io.Reader](r: *mut JsonReader![R], first: Start) -> core.Result![JsonValue, JsonError] {
    match move first {
        Start.Value(v) => { return core.Result.Ok(move v); }
        Start.Array => {
            var items = collections.Vec![JsonValue]();
            for {
                const tok = r.next_token()?;
                const at_end = match tok.&.* { JsonToken.EndArray => true, _ => false, };
                if at_end {
                    break;
                }
                const item = start_of(move tok);
                items.push(build@(region: active_region())(r, move item)?);
            }
            return core.Result.Ok(JsonValue.Array(items));
        }
        Start.Object => {
            var members = collections.HashMap![String, JsonValue](8);
            for {
                match r.next_token()? {
                    JsonToken.Key(k) => {
                        const key = String(k);
                        const item = start_of(r.next_token()?);
                        // The last one of duplicate keys wins.
                        members.insert(move key, build@(region: active_region())(r, move item)?);
                    }
                    _ => { break; }
                }
            }
            return core.Result.Ok(JsonValue.Object(members));
        }
        Start.Other => {}
    }
    // The reader only yields tokens that can start a value here.
    return core.Result.Err(r.error(JsonErrorKind.UnexpectedChar));
}

/// Reads a whole document.
pub fun parse_reader![R: io.Reader](source: *mut R) -> core.Result![JsonValue, JsonError] {
    var r = JsonReader(source);
    const first = start_of(r.next_token()?);
    const doc = build@(region: active_region())(r.&mut, move first)?;
    r.next_token()?; // Anything but the end is an error.
    return core.Result.Ok(doc);
}

/// Parses a whole document.
pub fun parse(src: str) -> core.Result![JsonValue, JsonError] {
    var cursor = io.Cursor(src.as_bytes());
    return parse_reader@(region: active_region())(cursor.&mut);
}

// Where JsonWriter is.
const WRITE_ROOT: u8 = 0;
const WRITE_DONE: u8 = 1;
const WRITE_FIRST_ELEM: u8 = 2;
const WRITE_ELEM: u8 = 3;
const WRITE_FIRST_KEY: u8 = 4;
const WRITE_KEY: u8 = 5;
const WRITE_MEMBER: u8 = 6;

type Written = core.Result![(), io.IoError];

/// Writes one JSON document. Commas, colons, and indentation are added
/// automatically, and calls that would produce invalid JSON (a value without a key
/// in an object, a mismatched `end_*`, a second top-level value, NaN) fail with
/// `InvalidInput`.
///
/// Every piece is a separate write, so wrap files and sockets in `io.BufWriter`.
pub struct JsonWriter![W: io.Writer] {
    out: W;
    state: u8;
    /// States to return to when containers end.
    open: collections.Vec![u8];
    /// Spaces per nesting level; `0` writes everything on one line.
    indent: usize;

    pub fun new(out: W, indent: usize = 0) -> Self {
        return JsonWriter![W].{
            out: move out,
            state: WRITE_ROOT,
            open: collections.Vec![u8](),
            indent: indent,
        };
    }

    @[unsafe]
    fun raw(self: *mut Self, data: []u8) -> Written {
        var off: usize = 0;
        for off < data.len() {
            const n = self.out.write(ptr_offset(slice_ptr(data), off), data.len() - off)?;
            if n == 0 {
                return Written.Err(io.IoError.UnexpectedEof);
            }
            off += n;
        }
        return Written.Ok(());
    }

    fun new_line(self: *mut Self) -> Written {
        if self.indent > 0 {
            self.raw("\n".as_bytes())?;
            for var i: usize = 0; i < self.indent * self.open.len(); i += 1 {
                self.raw(" ".as_bytes())?;
            }
        }
        return Written.Ok(());
    }

    /// Writes what has to precede a value here.
    fun before_value(self: *mut Self) -> Written {
        if self.state == WRITE_ROOT {
            self.state = WRITE_DONE;
        } elif self.state == WRITE_MEMBER {
            self.state = WRITE_KEY;
        } elif self.state == WRITE_FIRST_ELEM or self.state == WRITE_ELEM {
            if self.state == WRITE_ELEM {
                self.raw(",".as_bytes())?;
            }
            self.state = WRITE_ELEM;
            return self.new_line();
        } else {
            return Written.Err(io.IoError.InvalidInput);
        }
        return Written.Ok(());
    }

    fun begin(self: *mut Self, bracket: str, state: u8) -> Written {
        self.before_value()?;
        self.open.push(self.state);
        self.state = state;
        return self.raw(bracket.as_bytes());
    }

    fun end(self: *mut Self, bracket: str, empty: u8, filled: u8) -> Written {
        const was_filled = self.state == filled;
        if not was_filled and self.state != empty {
            return Written.Err(io.IoError.InvalidInput);
        }
        self.state = self.open.pop().unwrap_or(WRITE_DONE);
        if was_filled {
            self.new_line()?;
        }
        return self.raw(bracket.as_bytes());
    }

    pub fun begin_object(self: *mut Self) -> Written { return self.begin("{", WRITE_FIRST_KEY); }
    pub fun end_object(self: *mut Self) -> Written { return self.end("}", WRITE_FIRST_KEY, WRITE_KEY); }
    pub fun begin_array(self: *mut Self) -> Written { return self.begin("[", WRITE_FIRST_ELEM); }
    pub fun end_array(self: *mut Self) -> Written { return self.end("]", WRITE_FIRST_ELEM, WRITE_ELEM); }

    /// Starts a member of an object; its value has to follow.
    pub fun key(self: *mut Self, k: str) -> Written {
        if self.state == WRITE_KEY {
            self.raw(",".as_bytes())?;
        } elif self.state != WRITE_FIRST_KEY {
            return Written.Err(io.IoError.InvalidInput);
        }
        self.state = WRITE_MEMBER;
        self.new_line()?;
        self.quoted(k)?;
        return self.raw(if self.indent > 0 { yield ": "; } else { yield ":"; }.as_bytes());
    }

    fun quoted(self: *mut Self, s: str) -> Written {
        const bytes = s.as_bytes();
        self.raw("\"".as_bytes())?;
        var start: usize = 0;
        for var i: usize = 0; i < bytes.len(); i += 1 {
            const c = bytes[i];
            if c >= 32 and c != 34 and c != 92 {
                continue;
            }
            self.raw(bytes[start..i])?;
            start = i + 1;
            const short = match c {
                34 => "\\\"",
                92 => "\\\\",
                8 => "\\b",
                9 => "\\t",
                10 => "\\n",
                12 => "\\f",
                13 => "\\r",
                _ => "",
            };
            if short.len() > 0 {
                self.raw(short.as_bytes())?;
            } else {
                self.raw("\\u00".as_bytes())?;
                const hex = "0123456789abcdef".as_bytes();
                const hi = (c >> 4) as usize;
                const lo = (c & 15) as usize;
                self.raw(hex[hi..hi + 1])?;
                self.raw(hex[lo..lo + 1])?;
            }
        }
        self.raw(bytes[start..])?;
        return self.raw("\"".as_bytes());
    }

    pub fun write_str(self: *mut Self, s: str) -> Written {
        self.before_value()?;
        return self.quoted(s);
    }

    pub fun write_i64(self: *mut Self, n: i64) -> Written {
        self.before_value()?;
        if n < 0 {
            self.raw("-".as_bytes())?;
            // Negating after adding one keeps the smallest i64 in range.
            return self.digits((-(n + 1)) as u64 + 1);
        }
        return self.digits(n as u64);
    }

    pub fun write_u64(self: *mut Self, n: u64) -> Written {
        self.before_value()?;
        return self.digits(n);
    }

    fun digits(self: *mut Self, n: u64) -> Written {
        var buf: [20]u8;
        var rest = n;
        var at: usize = 20;
        for {
            at -= 1;
            buf[at] = (48 + rest % 10) as u8;
            rest = rest / 10;
            if rest == 0 {
                break;
            }
        }
        return self.raw(buf[at..20]);
    }

    @[unsafe]
    pub fun write_bigint(self: *mut Self, n: bigint) -> Written {
        self.before_value()?;
        var buf = collections.ByteBuf(64);
        var len = slang_rt_bigint_to_decimal(n, buf.data, buf.capacity as i64) as usize;
        if len > buf.capacity {
            buf.reserve(len);
            len = slang_rt_bigint_to_decimal(n, buf.data, buf.capacity as i64) as usize;
        }
        buf.length = len;
        return self.raw(buf.as_bytes());
    }

    /// Writes a number that reads back as the same `f64`. JSON has no NaN or
    /// infinity, so those fail.
    @[unsafe]
    pub fun write_f64(self: *mut Self, x: f64) -> Written {
        if x - x != 0.0 {
            return Written.Err(io.IoError.InvalidInput);
        }
        self.before_value()?;
        var buf: [32]u8;
        const len = slang_rt_format_f64(x, slice_ptr(buf[..]) as *mut u8) as usize;
        return self.raw(buf[0..len]);
    }

    pub fun write_bool(self: *mut Self, b: bool) -> Written {
        self.before_value()?;
        return self.raw(if b { yield "true"; } else { yield "false"; }.as_bytes());
    }

    pub fun write_null(self: *mut Self) -> Written {
        self.before_value()?;
        return self.raw("null".as_bytes());
    }

    /// Writes any value: numbers, `bool`, `str`, `()`, `JsonValue`, `Option`,
    /// `Vec`, `HashMap` with `str` keys, slices, arrays, tuples, unions, and
    /// structs of these, or a pointer to one. A type with a method
    /// `to_json![W: io.Writer](self: *Self, w: *mut JsonWriter![W]) -> Result![(), io.IoError]`
    /// writes itself.
    pub fun write![T](self: *mut Self, val: T) -> Written {
        derive_to_json(self, val);
        return Written.Ok(());
    }

    /// Writes one member of an object.
    pub fun field![T](self: *mut Self, k: str, val: T) -> Written {
        self.key(k)?;
        return self.write(move val);
    }

    pub fun flush(self: *mut Self) -> Written {
        return self.out.flush();
    }
}

fun write_slice![W: io.Writer, T](w: *mut JsonWriter![W], items: []T) -> Written {
    w.begin_array()?;
    for var i: usize = 0; i < items.len(); i += 1 {
        w.write(items[i].&)?;
    }
    return w.end_array();
}

fun write_vec![W: io.Writer, T](w: *mut JsonWriter![W], items: *collections.Vec![T]) -> Written {
    return write_slice(w, items.as_slice());
}

fun write_string_map![W: io.Writer, V](w: *mut JsonWriter![W], map: *collections.HashMap![String, V]) -> Written {
    w.begin_object()?;
    for var i = map.next_slot(0); i < map.capacity; i = map.next_slot(i + 1) {
        w.field(map.key_at(i).*.as_str(), map.val_at(i))?;
    }
    return w.end_object();
}

fun write_map![W: io.Writer, V](w: *mut JsonWriter![W], map: *collections.HashMap![str, V]) -> Written {
    w.begin_object()?;
    for var i = map.next_slot(0); i < map.capacity; i = map.next_slot(i + 1) {
        w.field(map.key_at(i).*, map.val_at(i))?;
    }
    return w.end_object();
}

fun write_option![W: io.Writer, T](w: *mut JsonWriter![W], opt: *core.Option![T]) -> Written {
    return match opt.* {
        core.Option.Some(v) => w.write(v.&),
        core.Option.None => w.write_null(),
    };
}

fun write_value![W: io.Writer](w: *mut JsonWriter![W], v: *JsonValue) -> Written {
    return match v.* {
        JsonValue.Null => w.write_null(),
        JsonValue.Bool(b) => w.write_bool(b),
        JsonValue.Int(n) => w.write_i64(n),
        JsonValue.BigInt(n) => w.write_bigint(n),
        JsonValue.Float(x) => w.write_f64(x),
        JsonValue.Str(s) => w.write_str(s),
        JsonValue.Array(items) => write_vec(w, items.&),
        JsonValue.Object(members) => write_string_map(w, members.&),
    };
}

/// Writes `val` as a whole document; see `JsonWriter.write` for what it can be.
pub fun encode_writer![W: io.Writer, T](out: *mut W, val: T, indent: usize = 0) -> Written {
    var w = JsonWriter(out, indent);
    w.write(move val)?;
    return w.flush();
}

fun encode_indented![T](val: T, indent: usize) -> core.Result![String, JsonError] {
    var out = io.MemWriter();
    match encode_writer(out.&mut, move val, indent) {
        core.Result.Ok(_) => {}
        core.Result.Err(e) => { return core.Result.Err(JsonError.{ kind: JsonErrorKind.Io(e), pos: 0 }); }
    }
    return core.Result.Ok(String(out.as_str()));
}

/// Encodes `val` on one line.
pub fun encode![T](val: T) -> core.Result![String, JsonError] {
    return encode_indented@(region: active_region())(move val, 0);
}

/// Encodes `val` indented by two spaces.
pub fun encode_pretty![T](val: T) -> core.Result![String, JsonError] {
    return encode_indented@(region: active_region())(move val, 2);
}
