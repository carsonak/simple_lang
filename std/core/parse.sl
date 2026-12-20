/// Numbers read from text: `i64.from_str("42")` and the same for every number
/// type, through the functions of this file.

extern "C" fun slang_rt_parse_f64(text: RawPtr, len: i64, out: *mut f64) -> i32;
extern "C" fun slang_rt_bigint_from_decimal(text: RawPtr, len: i64) -> bigint;

/// Reads a floating-point number that fills `b`: 1, or 0 when it is too large
/// for `f64`, or -1 when `b` is no number.
@[unsafe]
fun parse_f64(b: []u8, out: *mut f64) -> i32 {
    return slang_rt_parse_f64(slice_ptr(b), b.len() as i64, out);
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

/// The size of a whole number in `b`, after its sign, while it fits 128 bits.
fun magnitude(b: []u8, at: usize) -> Result![u128, ParseError] {
    check_digits(b, at)?;
    var acc: u128 = 0;
    var i = at;
    for i < b.len() {
        acc = match acc.checked_mul(10) {
            Option.Some(v) => match v.checked_add((b[i] - 48) as u128) {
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
    const ten = 10 as T;
    // Tiny widths (i1..i4, u1..u3) cannot hold 10 directly: accumulate in u128.
    if (ten as i64) != 10 {
        const mag = magnitude(b, sign.at)?;
        if not sign.negative {
            const v = mag as T;
            if v < (0 as T) or (v as u128) != mag {
                return Result.Err(ParseError.OutOfRange);
            }
            return Result.Ok(v);
        }
        if mag == 0 {
            return Result.Ok(0 as T);
        }
        const is_signed = ((-1 as i128) as T) < (0 as T);
        if not is_signed or mag > 170141183460469231731687303715884105728 {
            return Result.Err(ParseError.OutOfRange);
        }
        const w = 0 - ((mag - 1) as i128) - 1;
        const v = w as T;
        if (v as i128) != w {
            return Result.Err(ParseError.OutOfRange);
        }
        return Result.Ok(v);
    }
    check_digits(b, sign.at)?;
    const is_signed = ((-1 as i8) as T) < (0 as T);
    if sign.negative and not is_signed {
        var j = sign.at;
        for j < b.len() {
            if b[j] != 48 {
                return Result.Err(ParseError.OutOfRange);
            }
            j += 1;
        }
        return Result.Ok(0 as T);
    }
    var acc = 0 as T;
    var i = sign.at;
    for i < b.len() {
        const d = (b[i] - 48) as T;
        acc = match acc.checked_mul(ten) {
            Option.Some(v) => {
                const next = if sign.negative {
                    yield v.checked_sub(d);
                } else {
                    yield v.checked_add(d);
                };
                yield match next {
                    Option.Some(w) => w,
                    Option.None => { return Result.Err(ParseError.OutOfRange); },
                };
            },
            Option.None => { return Result.Err(ParseError.OutOfRange); },
        };
        i += 1;
    }
    return Result.Ok(acc);
}

/// What `f64.from_str` calls: a decimal number such as `"-1.5e3"`, or `inf`
/// or `nan`.
fun f64_from_str(text: str) -> Result![f64, ParseError] {
    const b = text as []u8;
    if b.len() == 0 {
        return Result.Err(ParseError.Empty);
    }
    var value: f64 = 0.0;
    const read = parse_f64(b, value.&mut);
    if read < 0 {
        return Result.Err(ParseError.InvalidDigit);
    }
    if read == 0 {
        return Result.Err(ParseError.OutOfRange);
    }
    return Result.Ok(value);
}

/// What `f32.from_str` calls; a number too large for `f32` is out of range.
fun f32_from_str(text: str) -> Result![f32, ParseError] {
    const wide = f64_from_str(text)?;
    const narrow = wide as f32;
    // Only infinity lies beyond the largest f32 and the largest f64.
    const most_f32: f64 = 3.4028234663852886e38;
    const most_f64: f64 = 1.7976931348623157e308;
    const back = narrow as f64;
    if (back > most_f32 or back < -most_f32) and wide <= most_f64 and wide >= -most_f64 {
        return Result.Err(ParseError.OutOfRange);
    }
    return Result.Ok(narrow);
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
                Result.Ok(v) => { exponent += v; },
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
    var ten: bigint = 1;
    var n = exponent;
    if n < 0 {
        n = -n;
    }
    for n > 0 {
        ten = ten * 10;
        n -= 1;
    }
    const m = bigfloat.from_bigint(mantissa, digits);
    const scale = bigfloat.from_bigint(ten, digits);
    if exponent < 0 {
        return Result.Ok(m / scale);
    }
    return Result.Ok(m * scale);
}
