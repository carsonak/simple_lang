/// Numbers read from text: `i64.from_str("42")` and the same for every number
/// type, through the functions of this file.

extern "C" fun slang_rt_parse_f64(text: RawPtr, len: i64, out: *mut f64) -> i32;
extern "C" fun slang_rt_parse_f32(text: RawPtr, len: i64, out: *mut f32) -> i32;
extern "C" fun slang_rt_bigint_from_decimal(text: RawPtr, len: i64) -> bigint;

/// Reads a floating-point number that fills `b`: 1, or 0 when it is too large
/// for `f64`, or -1 when `b` is no number.
@[unsafe]
fun parse_f64(b: []u8, out: *mut f64) -> i32 {
    return slang_rt_parse_f64(slice_ptr(b), b.len() as i64, out);
}

/// Like `parse_f64`. An `f64` that is rounded again would sometimes be off.
@[unsafe]
fun parse_f32(b: []u8, out: *mut f32) -> i32 {
    return slang_rt_parse_f32(slice_ptr(b), b.len() as i64, out);
}

/// The whole number that the digits in `b`, after an optional sign, write.
@[unsafe]
fun decimal_bigint(b: []u8) -> bigint {
    return slang_rt_bigint_from_decimal(slice_ptr(b), b.len() as i64);
}

/// Why text is not a number of the type asked for.
pub enum ParseError {
    /// The text is empty, or only a sign.
    Empty,
    /// A character that does not belong in a number of the type.
    InvalidDigit,
    /// The number does not fit the type.
    OutOfRange,
    /// A ratio with zero below the line, such as `"1/0"`.
    ZeroDenominator,
}

/// What `T.from_str(text)` promises: the value that `text` writes, or why
/// there is none. Every number type fits it, and any type may.
pub interface FromStr {
    fun from_str(text: str) -> Result![Self, ParseError];
}

/// Where the digits of a whole number start, after an optional sign.
struct Sign { negative: bool; at: usize; }

/// Reads an optional `+` or `-` at the start of `b`.
fun read_sign(b: []u8) -> Sign {
    if b.len() > 0 and (b[0] == 45 or b[0] == 43) {
        return Sign.{ negative: b[0] == 45, at: 1 };
    }
    return Sign.{ negative: false, at: 0 };
}

/// Checks that `b` from `at` on is one or more decimal digits.
fun check_digits(b: []u8, at: usize) -> Result![(), ParseError] {
    if at == b.len() {
        return Result.Err(ParseError.Empty);
    }
    var i = at;
    for i < b.len() {
        if b[i] < 48 or b[i] > 57 {
            return Result.Err(ParseError.InvalidDigit);
        }
        i += 1;
    }
    return Result.Ok(());
}

/// The size of a whole number in `b`, after its sign, while it fits 512 bits.
fun magnitude(b: []u8, at: usize) -> Result![u512, ParseError] {
    check_digits(b, at)?;
    var acc: u512 = 0;
    var i = at;
    for i < b.len() {
        acc = match acc.checked_mul(10) {
            Option.Some(v) => match v.checked_add((b[i] - 48) as u512) {
                Option.Some(w) => w,
                Option.None => { return Result.Err(ParseError.OutOfRange); },
            },
            Option.None => { return Result.Err(ParseError.OutOfRange); },
        };
        i += 1;
    }
    return Result.Ok(acc);
}

/// What `T.from_str` calls for any fixed-width integer type `T` (`i1..i512`,
/// `u1..u512`, `isize`, `usize`): the decimal number in `text`, with an
/// optional `+` or `-` and nothing around it.
fun int_from_str![T: Numeric + Ord](text: str) -> Result![T, ParseError] {
    const b = text as []u8;
    const sign = read_sign(b);
    const mag = magnitude(b, sign.at)?;
    // Converting back tells whether the value fits: a cast keeps only the
    // bits of T.
    if not sign.negative {
        const v = mag as T;
        if v < (0 as T) or (v as u512) != mag {
            return Result.Err(ParseError.OutOfRange);
        }
        return Result.Ok(v);
    }
    if mag == 0 {
        return Result.Ok(0 as T);
    }
    const is_signed = ((-1 as i512) as T) < (0 as T);
    const half: u512 = 1 as u512 << 511;
    if not is_signed or mag > half {
        return Result.Err(ParseError.OutOfRange);
    }
    // -(mag - 1) - 1 reaches the smallest i512 without overflow.
    const w = 0 - ((mag - 1) as i512) - 1;
    const v = w as T;
    if (v as i512) != w {
        return Result.Err(ParseError.OutOfRange);
    }
    return Result.Ok(v);
}

/// What `f64.from_str` calls: a decimal number such as `"-1.5e3"`, or `inf`
/// or `nan`.
fun f64_from_str(text: str) -> Result![f64, ParseError] {
    var value: f64 = 0.0;
    const read = parse_f64(text as []u8, value.&mut);
    check_read(text, read)?;
    return Result.Ok(value);
}

/// What `f32.from_str` calls; a number too large for `f32` is out of range.
fun f32_from_str(text: str) -> Result![f32, ParseError] {
    var value: f32 = 0.0;
    const read = parse_f32(text as []u8, value.&mut);
    check_read(text, read)?;
    return Result.Ok(value);
}

/// Says what is wrong with `text` after `parse_f64` or `parse_f32` gave `read`.
fun check_read(text: str, read: i32) -> Result![(), ParseError] {
    if text.len() == 0 {
        return Result.Err(ParseError.Empty);
    }
    if read < 0 {
        return Result.Err(ParseError.InvalidDigit);
    }
    if read == 0 {
        return Result.Err(ParseError.OutOfRange);
    }
    return Result.Ok(());
}

/// What `bigint.from_str` calls: a decimal number of any size.
fun bigint_from_str(text: str) -> Result![bigint, ParseError] {
    const b = text as []u8;
    check_digits(b, read_sign(b).at)?;
    return Result.Ok(decimal_bigint(b));
}

/// What `bigrat.from_str` calls: `"p"` or `"p/q"` of whole numbers; the sign
/// may stand before either.
fun bigrat_from_str(text: str) -> Result![bigrat, ParseError] {
    const b = text as []u8;
    var slash = b.len();
    var i: usize = 0;
    for i < b.len() {
        if b[i] == 47 {
            slash = i;
            break;
        }
        i += 1;
    }
    const num = bigint_from_str(text[0..slash])?;
    if slash == b.len() {
        return Result.Ok(num as bigrat);
    }
    const den = bigint_from_str(text[slash + 1..b.len()])?;
    if den == 0 {
        return Result.Err(ParseError.ZeroDenominator);
    }
    return Result.Ok((num as bigrat) / (den as bigrat));
}

/// The largest power of ten that `bigfloat.from_str` takes. It works that power
/// out in full, so a few characters could keep a program busy for hours.
const MOST_EXPONENT: i64 = 1_000_000;

/// What `bigfloat.from_str(text, digits)` calls: a decimal number such as
/// `"-1.25e-3"`, rounded to `digits` decimal digits.
fun bigfloat_from_str(text: str, digits: i64) -> Result![bigfloat, ParseError] {
    const b = text as []u8;
    const sign = read_sign(b);
    if sign.at == b.len() {
        return Result.Err(ParseError.Empty);
    }
    var mantissa: bigint = 0;
    var exponent: i64 = 0;
    var seen_digit = false;
    var seen_point = false;
    var i = sign.at;
    for i < b.len() {
        const c = b[i];
        if c >= 48 and c <= 57 {
            mantissa = mantissa * 10 + ((c - 48) as bigint);
            if seen_point {
                exponent -= 1;
            }
            seen_digit = true;
        } else if c == 46 and not seen_point {
            seen_point = true;
        } else if (c == 101 or c == 69) and seen_digit {
            match int_from_str![i64](text[i + 1..b.len()]) {
                Result.Ok(v) => {
                    match exponent.checked_add(v) {
                        Option.Some(sum) => { exponent = sum; },
                        Option.None => { return Result.Err(ParseError.OutOfRange); },
                    }
                },
                Result.Err(why) => {
                    return Result.Err(match why {
                        ParseError.OutOfRange => ParseError.OutOfRange,
                        _ => ParseError.InvalidDigit,
                    });
                },
            }
            break;
        } else {
            return Result.Err(ParseError.InvalidDigit);
        }
        i += 1;
    }
    if not seen_digit {
        return Result.Err(ParseError.InvalidDigit);
    }
    if sign.negative {
        mantissa = -mantissa;
    }
    if exponent > MOST_EXPONENT or exponent < -MOST_EXPONENT {
        return Result.Err(ParseError.OutOfRange);
    }
    const power = if exponent < 0 { yield -exponent; } else { yield exponent; };
    const m = bigfloat.from_bigint(mantissa, digits);
    const scale = bigfloat.from_bigint((10 as bigint) ** power, digits);
    if exponent < 0 {
        return Result.Ok(m / scale);
    }
    return Result.Ok(m * scale);
}
