/// Writing JSON: JsonWriter, and encoding of any value.

import std.collections;
import std.io;

// Where JsonWriter is.
const WRITE_ROOT: u8 = 0;
const WRITE_DONE: u8 = 1;
const WRITE_FIRST_ELEM: u8 = 2;
const WRITE_ELEM: u8 = 3;
const WRITE_FIRST_KEY: u8 = 4;
const WRITE_KEY: u8 = 5;
const WRITE_MEMBER: u8 = 6;

type Written = Result![(), io.IoError];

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

    fun raw(self: *mut Self, data: []u8) -> Written {
        // `out` may be a pointer itself, so `io.write_fully` cannot take it.
        var off: usize = 0;
        for off < data.len() {
            const n = self.out.write(data[off..])?;
            if n == 0 {
                return Written.Err(io.IoError.UnexpectedEof);
            }
            off += n;
        }
        return Written.Ok(());
    }

    fun new_line(self: *mut Self) -> Written {
        if self.indent > 0 {
            self.raw("\n" as []u8)?;
            for var i: usize = 0; i < self.indent * self.open.len(); i += 1 {
                self.raw(" " as []u8)?;
            }
        }
        return Written.Ok(());
    }

    /// Writes what has to precede a value here.
    fun before_value(self: *mut Self) -> Written {
        if self.state == WRITE_ROOT {
            self.state = WRITE_DONE;
        } else if self.state == WRITE_MEMBER {
            self.state = WRITE_KEY;
        } else if self.state == WRITE_FIRST_ELEM or self.state == WRITE_ELEM {
            if self.state == WRITE_ELEM {
                self.raw("," as []u8)?;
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
        return self.raw(bracket as []u8);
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
        return self.raw(bracket as []u8);
    }

    pub fun begin_object(self: *mut Self) -> Written { return self.begin("{", WRITE_FIRST_KEY); }
    pub fun end_object(self: *mut Self) -> Written { return self.end("}", WRITE_FIRST_KEY, WRITE_KEY); }
    pub fun begin_array(self: *mut Self) -> Written { return self.begin("[", WRITE_FIRST_ELEM); }
    pub fun end_array(self: *mut Self) -> Written { return self.end("]", WRITE_FIRST_ELEM, WRITE_ELEM); }

    /// Starts a member of an object; its value has to follow.
    pub fun key(self: *mut Self, k: str) -> Written {
        if self.state == WRITE_KEY {
            self.raw("," as []u8)?;
        } else if self.state != WRITE_FIRST_KEY {
            return Written.Err(io.IoError.InvalidInput);
        }
        self.state = WRITE_MEMBER;
        self.new_line()?;
        self.quoted(k)?;
        return self.raw(if self.indent > 0 { yield ": "; } else { yield ":"; } as []u8);
    }

    fun quoted(self: *mut Self, s: str) -> Written {
        const bytes = s as []u8;
        self.raw("\"" as []u8)?;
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
                self.raw(short as []u8)?;
            } else {
                self.raw("\\u00" as []u8)?;
                const hex = "0123456789abcdef" as []u8;
                const hi = (c >> 4) as usize;
                const lo = (c & 15) as usize;
                self.raw(hex[hi..hi + 1])?;
                self.raw(hex[lo..lo + 1])?;
            }
        }
        self.raw(bytes[start..])?;
        return self.raw("\"" as []u8);
    }

    pub fun write_str(self: *mut Self, s: str) -> Written {
        self.before_value()?;
        return self.quoted(s);
    }

    pub fun write_i64(self: *mut Self, n: i64) -> Written {
        self.before_value()?;
        if n < 0 {
            self.raw("-" as []u8)?;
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
        var buf = collections.ByteBuf();
        buf.resize(64);
        const len = slang_rt_bigint_to_decimal(n, slice_ptr(buf as []u8), buf.len() as i64) as usize;
        if len > buf.len() {
            buf.resize(len);
            _ = slang_rt_bigint_to_decimal(n, slice_ptr(buf as []u8), buf.len() as i64);
        }
        return self.raw((buf as []u8)[0..len]);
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
        const len = slang_rt_format_f64(x, slice_ptr(buf[..])) as usize;
        return self.raw(buf[0..len]);
    }

    pub fun write_bool(self: *mut Self, b: bool) -> Written {
        self.before_value()?;
        return self.raw(if b { yield "true"; } else { yield "false"; } as []u8);
    }

    pub fun write_null(self: *mut Self) -> Written {
        self.before_value()?;
        return self.raw("null" as []u8);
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
    for item <- items {
        w.write(item.&)?;
    }
    return w.end_array();
}

fun write_vec![W: io.Writer, T](w: *mut JsonWriter![W], items: *collections.Vec![T]) -> Written {
    return write_slice(w, items[..]);
}

/// Writes the members of an object in their order, which is that of their keys.
fun write_object![W: io.Writer](w: *mut JsonWriter![W], object: *JsonObject) -> Written {
    w.begin_object()?;
    for m <- object.members() {
        w.field(m.key[..], m.value.&)?;
    }
    return w.end_object();
}

fun write_string_map![W: io.Writer, V](w: *mut JsonWriter![W], map: *collections.HashMap![String, V]) -> Written {
    w.begin_object()?;
    for key, value <- map {
        w.field(key[..], value.&)?;
    }
    return w.end_object();
}

fun write_map![W: io.Writer, V](w: *mut JsonWriter![W], map: *collections.HashMap![str, V]) -> Written {
    w.begin_object()?;
    for key, value <- map {
        w.field(key, value.&)?;
    }
    return w.end_object();
}

fun write_option![W: io.Writer, T](w: *mut JsonWriter![W], opt: *Option![T]) -> Written {
    return match opt.* {
        Option.Some(v) => w.write(v.&),
        Option.None => w.write_null(),
    };
}

fun write_value![W: io.Writer](w: *mut JsonWriter![W], v: *JsonValue) -> Written {
    return match v.* {
        JsonValue.Null => w.write_null(),
        JsonValue.Bool(b) => w.write_bool(b),
        JsonValue.Int(n) => w.write_i64(n),
        JsonValue.BigInt(n) => w.write_bigint(n),
        JsonValue.Float(x) => w.write_f64(x),
        JsonValue.Str(s) => w.write_str(s as str),
        JsonValue.Array(items) => write_vec(w, items.&),
        JsonValue.Object(object) => write_object(w, object.&),
    };
}

/// Writes `val` as a whole document; see `JsonWriter.write` for what it can be.
pub fun encode_writer![W: io.Writer, T](out: *mut W, val: T, indent: usize = 0) -> Written {
    var w = JsonWriter(out, indent: indent);
    w.write(move val)?;
    return w.flush();
}

fun encode_indented![T](val: T, indent: usize) -> Result![String, JsonError] {
    var out = io.MemWriter();
    match encode_writer(out.&mut, move val, indent: indent) {
        Result.Ok(_) => {}
        Result.Err(e) => { return Result.Err(JsonError.{ kind: JsonErrorKind.Io(e), pos: 0 }); }
    }
    return Result.Ok(String(out.as_str()));
}

/// Encodes `val` on one line.
pub fun encode![T](val: T) -> Result![String, JsonError] {
    return encode_indented@(region: active_region())(move val, 0);
}

/// Encodes `val` indented by two spaces.
pub fun encode_pretty![T](val: T) -> Result![String, JsonError] {
    return encode_indented@(region: active_region())(move val, 2);
}
