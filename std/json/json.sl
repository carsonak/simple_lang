/// @file std/json/json.sl
/// @brief JSON (RFC 8259): JsonValue documents, streaming JsonReader and JsonWriter, and encoding of any value.

import std.collections;
import std.io;

extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_bigint_from_decimal(text: RawPtr, len: i64) -> bigint;
extern "C" fun slang_rt_bigint_to_decimal(value: bigint, buf: RawPtr, cap: i64) -> i64;
extern "C" fun slang_rt_parse_f64(text: RawPtr, len: i64, out: *mut f64) -> i32;
extern "C" fun slang_rt_format_f64(value: f64, buf: RawPtr) -> i64;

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
    pub kind: JsonErrorKind;
    /// Byte offset in the input.
    pub pos: usize;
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
    /// The innermost container, when there is one.
    inner: u8;
    /// Those around it, one for each container that is open.
    open: collections.Vec![u8];
    expect: u8;
    pos: usize;
    max_depth: usize;

    pub fun new(source: R, max_depth: usize = 512) -> Self {
        return JsonReader![R].{
            input: io.BufReader(move source),
            text: collections.ByteBuf(cap: 64),
            inner: IN_ARRAY,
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
    fun peek(self: *mut Self) -> Result![i32, JsonError] {
        return match self.input.peek_byte() {
            Result.Ok(b) => Result![i32, JsonError].Ok(b),
            Result.Err(e) => Result![i32, JsonError].Err(self.error(JsonErrorKind.Io(e))),
        };
    }

    fun skip(self: *mut Self) {
        self.input.skip_byte();
        self.pos += 1;
    }

    /// Consumes the next byte, which must exist.
    fun take(self: *mut Self) -> Result![u8, JsonError] {
        const b = self.peek()?;
        if b < 0 {
            return Result.Err(self.error(JsonErrorKind.UnexpectedEof));
        }
        self.skip();
        return Result.Ok(b as u8);
    }

    fun unexpected(self: *Self, b: i32) -> JsonError {
        return self.error(if b < 0 { yield JsonErrorKind.UnexpectedEof; } else { yield JsonErrorKind.UnexpectedChar; });
    }

    /// Skips whitespace and returns the byte after it.
    fun peek_token(self: *mut Self) -> Result![i32, JsonError] {
        var b = self.peek()?;
        for b == 32 or b == 10 or b == 13 or b == 9 {
            self.skip();
            b = self.peek()?;
        }
        return Result.Ok(b);
    }

    pub fun next_token(self: *mut Self) -> Result![JsonToken, JsonError] {
        var b = self.peek_token()?;
        if self.expect == READ_COMMA_OR_END {
            const depth = self.open.len();
            if depth == 0 {
                if b < 0 {
                    return Result.Ok(JsonToken.Eof);
                }
                return Result.Err(self.error(JsonErrorKind.TrailingData));
            }
            if b != 44 {
                return self.close(b);
            }
            self.skip();
            self.expect = if self.inner == IN_OBJECT { yield READ_KEY; } else { yield READ_VALUE; };
            b = self.peek_token()?;
        }
        if self.expect == READ_KEY or self.expect == READ_KEY_OR_END {
            if b != 34 {
                if self.expect == READ_KEY_OR_END {
                    return self.close(b);
                }
                return Result.Err(self.unexpected(b));
            }
            self.read_string()?;
            const colon = self.peek_token()?;
            if colon != 58 {
                return Result.Err(self.unexpected(colon));
            }
            self.skip();
            self.expect = READ_VALUE;
            return Result.Ok(JsonToken.Key(self.text.as_str()));
        }
        if b == 93 and self.expect == READ_VALUE_OR_END {
            return self.close(b);
        }
        return self.read_value(b);
    }

    /// Ends the innermost container, whose closing bracket `b` must be.
    fun close(self: *mut Self, b: i32) -> Result![JsonToken, JsonError] {
        const in_object = self.inner == IN_OBJECT;
        const closing: i32 = if in_object { yield 125; } else { yield 93; };
        if b != closing {
            return Result.Err(self.unexpected(b));
        }
        self.skip();
        self.inner = self.open.pop().unwrap_or(IN_ARRAY);
        self.expect = READ_COMMA_OR_END;
        return Result.Ok(if in_object { yield JsonToken.EndObject; } else { yield JsonToken.EndArray; });
    }

    fun read_value(self: *mut Self, b: i32) -> Result![JsonToken, JsonError] {
        if b == 123 or b == 91 {
            if self.open.len() >= self.max_depth {
                return Result.Err(self.error(JsonErrorKind.TooDeep));
            }
            self.skip();
            if b == 123 {
                self.open.push(self.inner);
                self.inner = IN_OBJECT;
                self.expect = READ_KEY_OR_END;
                return Result.Ok(JsonToken.BeginObject);
            }
            self.open.push(self.inner);
            self.inner = IN_ARRAY;
            self.expect = READ_VALUE_OR_END;
            return Result.Ok(JsonToken.BeginArray);
        }
        self.expect = READ_COMMA_OR_END;
        if b == 34 {
            self.read_string()?;
            return Result.Ok(JsonToken.Str(self.text.as_str()));
        }
        if b == 45 or (b >= 48 and b <= 57) {
            return self.read_number();
        }
        if b == 116 {
            self.read_literal("true")?;
            return Result.Ok(JsonToken.Bool(true));
        }
        if b == 102 {
            self.read_literal("false")?;
            return Result.Ok(JsonToken.Bool(false));
        }
        if b == 110 {
            self.read_literal("null")?;
            return Result.Ok(JsonToken.Null);
        }
        return Result.Err(self.unexpected(b));
    }

    fun read_literal(self: *mut Self, word: str) -> Result![(), JsonError] {
        const bytes = word as []u8;
        for var i: usize = 0; i < bytes.len(); i += 1 {
            const b = self.peek()?;
            if b != (bytes[i] as i32) {
                return Result.Err(self.error(JsonErrorKind.InvalidLiteral));
            }
            self.skip();
        }
        return Result.Ok(());
    }

    /// Appends digits to the text; there must be at least one.
    fun read_digits(self: *mut Self) -> Result![(), JsonError] {
        var b = self.peek()?;
        if b < 48 or b > 57 {
            return Result.Err(self.error(JsonErrorKind.InvalidNumber));
        }
        for b >= 48 and b <= 57 {
            self.text.push_byte(b as u8);
            self.skip();
            b = self.peek()?;
        }
        return Result.Ok(());
    }

    @[unsafe]
    fun read_number(self: *mut Self) -> Result![JsonToken, JsonError] {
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
            return Result.Err(self.error(JsonErrorKind.InvalidNumber));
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

        const bytes = self.text as []u8;
        if not is_int {
            var value: f64 = 0.0;
            if slang_rt_parse_f64(slice_ptr(bytes), bytes.len() as i64, value.&mut) == 0 {
                return Result.Err(self.error(JsonErrorKind.NumberOutOfRange));
            }
            return Result.Ok(JsonToken.Float(value));
        }
        // Accumulate below zero: that side has room for the smallest i64.
        var acc: i64 = 0;
        for var i = first; i < bytes.len(); i += 1 {
            const digit = (bytes[i] - 48) as i64;
            if acc < (-9223372036854775807 - 1 + digit) / 10 {
                return Result.Ok(JsonToken.BigInt(slang_rt_bigint_from_decimal(slice_ptr(bytes), bytes.len() as i64)));
            }
            acc = acc * 10 - digit;
        }
        if negative {
            return Result.Ok(JsonToken.Int(acc));
        }
        if acc < -9223372036854775807 {
            return Result.Ok(JsonToken.BigInt(slang_rt_bigint_from_decimal(slice_ptr(bytes), bytes.len() as i64)));
        }
        return Result.Ok(JsonToken.Int(-acc));
    }

    /// Reads a string, opening quote included, into `text`.
    @[unsafe]
    fun read_string(self: *mut Self) -> Result![(), JsonError] {
        self.text.clear();
        self.skip();
        for {
            // Plain bytes are copied as a run, straight from the read buffer.
            if self.peek()? >= 0 {
                const ahead = self.input.buffered();
                var n: usize = 0;
                for n < ahead.len() {
                    const b = ahead[n];
                    if b == 34 or b == 92 or b < 32 { break; }
                    n += 1;
                }
                self.text.push_bytes(ahead[..n]);
                self.input.consume(n);
                self.pos += n;
            }
            const c = self.take()?;
            if c == 34 {
                break;
            }
            if c == 92 {
                self.read_escape()?;
            } else if c < 32 {
                return Result.Err(self.error(JsonErrorKind.ControlChar));
            } else {
                self.text.push_byte(c);
            }
        }
        if str.from_utf8(self.text as []u8).is_err() {
            return Result.Err(self.error(JsonErrorKind.InvalidUtf8));
        }
        return Result.Ok(());
    }

    /// Reads what follows a backslash.
    fun read_escape(self: *mut Self) -> Result![(), JsonError] {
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
            return Result.Err(self.error(JsonErrorKind.InvalidEscape));
        }
        self.text.push_byte(plain);
        return Result.Ok(());
    }

    fun read_hex4(self: *mut Self) -> Result![u32, JsonError] {
        var value: u32 = 0;
        for var i = 0; i < 4; i += 1 {
            const c = self.take()? as u32;
            var digit: u32 = 16;
            if c >= 48 and c <= 57 { digit = c - 48; }
            else if c >= 97 and c <= 102 { digit = c - 87; }
            else if c >= 65 and c <= 70 { digit = c - 55; }
            if digit == 16 {
                return Result.Err(self.error(JsonErrorKind.InvalidEscape));
            }
            value = value * 16 + digit;
        }
        return Result.Ok(value);
    }

    fun read_unicode_escape(self: *mut Self) -> Result![(), JsonError] {
        var cp = self.read_hex4()?;
        if cp >= 0xD800 and cp <= 0xDFFF {
            // Characters past U+FFFF are written as a high and a low surrogate.
            var low: u32 = 0;
            if cp < 0xDC00 and self.take()? == 92 and self.take()? == 117 {
                low = self.read_hex4()?;
            }
            if low < 0xDC00 or low > 0xDFFF {
                return Result.Err(self.error(JsonErrorKind.InvalidEscape));
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        }
        if cp < 0x80 {
            self.text.push_byte(cp as u8);
            return Result.Ok(());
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
        return Result.Ok(());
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
    Object(JsonObject),

    pub fun is_null(self: *Self) -> bool {
        return match self.* { JsonValue.Null => true, _ => false, };
    }

    pub fun as_bool(self: *Self) -> Option![bool] {
        return match self.* { JsonValue.Bool(b) => Option![bool].Some(b), _ => Option![bool].None, };
    }

    pub fun as_i64(self: *Self) -> Option![i64] {
        return match self.* { JsonValue.Int(n) => Option![i64].Some(n), _ => Option![i64].None, };
    }

    /// Any integer, whatever its size.
    pub fun as_bigint(self: *Self) -> Option![bigint] {
        return match self.* {
            JsonValue.Int(n) => Option![bigint].Some(n as bigint),
            JsonValue.BigInt(n) => Option![bigint].Some(n),
            _ => Option![bigint].None,
        };
    }

    /// A float, or an integer that was written without a fraction.
    pub fun as_f64(self: *Self) -> Option![f64] {
        return match self.* {
            JsonValue.Float(x) => Option![f64].Some(x),
            JsonValue.Int(n) => Option![f64].Some(n as f64),
            _ => Option![f64].None,
        };
    }

    pub fun as_str(self: *Self) -> Option![str] {
        return match self.* { JsonValue.Str(s) => Option![str].Some(s as str), _ => Option![str].None, };
    }

    pub fun as_array(self: *Self) -> Option![*collections.Vec![JsonValue]] {
        return match self.* {
            JsonValue.Array(a) => Option![*collections.Vec![JsonValue]].Some(a.&),
            _ => Option![*collections.Vec![JsonValue]].None,
        };
    }

    pub fun as_object(self: *Self) -> Option![*JsonObject] {
        return match self.* {
            JsonValue.Object(o) => Option![*JsonObject].Some(o.&),
            _ => Option![*JsonObject].None,
        };
    }

    /// Member `key` of an object; `None` for anything else.
    pub fun get(self: *Self, key: str) -> Option![*JsonValue] {
        return match self.* { JsonValue.Object(o) => o.get(key), _ => Option![*JsonValue].None, };
    }

    /// Element `idx` of an array; `None` for anything else.
    pub fun at(self: *Self, idx: usize) -> Option![*JsonValue] {
        return match self.* { JsonValue.Array(a) => a.get(idx), _ => Option![*JsonValue].None, };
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

/// Lists that `build` fills while it reads: the elements and members of the
/// containers open at the moment, innermost last. Each container takes its
/// own at its end, in a list of exactly their number.
struct Pending {
    items: collections.Vec![JsonValue];
    members: collections.Vec![JsonMember];
}

/// Builds the value that starts with `first`. Recursion is bounded by the
/// nesting limit of the reader.
fun build![R: io.Reader](r: *mut JsonReader![R], first: Start, pending: *mut Pending) -> Result![JsonValue, JsonError] {
    match move first {
        Start.Value(v) => { return Result.Ok(move v); }
        Start.Array => {
            const start = pending.items.len();
            for {
                const tok = r.next_token()?;
                const at_end = match tok.&.* { JsonToken.EndArray => true, _ => false, };
                if at_end {
                    break;
                }
                const item = start_of(move tok);
                const value = build@(region: active_region())(r, move item, pending)?;
                pending.items.push(move value);
            }
            return Result.Ok(JsonValue.Array(pending.items.split_off(start)));
        }
        Start.Object => {
            const start = pending.members.len();
            for {
                match r.next_token()? {
                    JsonToken.Key(k) => {
                        const key = String(k);
                        const item = start_of(r.next_token()?);
                        const value = build@(region: active_region())(r, move item, pending)?;
                        pending.members.push(JsonMember.{ key: move key, value: move value });
                    }
                    _ => { break; }
                }
            }
            return Result.Ok(JsonValue.Object(JsonObject.of(pending.members.split_off(start))));
        }
        Start.Other => {}
    }
    // The reader only yields tokens that can start a value here.
    return Result.Err(r.error(JsonErrorKind.UnexpectedChar));
}

/// Reads a whole document.
pub fun parse_reader![R: io.Reader](source: *mut R) -> Result![JsonValue, JsonError] {
    var r = JsonReader(source);
    const first = start_of(r.next_token()?);
    var pending = Pending.{ items: collections.Vec![JsonValue](),
                            members: collections.Vec![JsonMember]() };
    const doc = build@(region: active_region())(r.&mut, move first, pending.&mut)?;
    _ = r.next_token()?; // Anything but the end is an error.
    return Result.Ok(doc);
}

/// Parses a whole document.
pub fun parse(src: str) -> Result![JsonValue, JsonError] {
    var cursor = io.Cursor(src as []u8);
    return parse_reader@(region: active_region())(cursor.&mut);
}
