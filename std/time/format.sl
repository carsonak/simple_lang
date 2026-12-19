/// @file std/time/format.sl
/// @brief Moments as text and back, in a few fixed formats. Other layouts
///        are written from the parts: `f"{d.day():02}.{d.month():02}."`.

import std.core;

/// A way to write a moment as text.
@[derive(Ord)]
pub enum Format {
    /// RFC 3339, as `2026-12-19T10:15:00Z`; also what `f"{t}"` writes.
    Rfc3339,
    /// The date of HTTP headers (RFC 9110), as `Sat, 19 Dec 2026 10:15:00 GMT`.
    Http,
    /// The date of e-mail (RFC 5322), as `Sat, 19 Dec 2026 10:15:00 +0000`.
    Email,
    /// Digits only, for file names: `20261219T101500Z`.
    Compact,
    /// Seconds since 1970-01-01 00:00:00 UTC, as `1797675300`.
    Unix,
}

/// Why a text is not a moment in the format that was asked for.
@[derive(Ord)]
pub struct ParseError {
    /// The byte at which the text stops fitting the format.
    pub at: usize;

    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        buf.write_str("not a time in that format, at byte ");
        buf.write_i64(self.at as i64);
    }
}

const DAY_NAMES: str = "MonTueWedThuFriSatSun";
const MONTH_NAMES: str = "JanFebMarAprMayJunJulAugSepOctNovDec";

/// A moment and a format, which prints as the moment in that format.
struct Formatted {
    t: Timestamp;
    format: Format;

    fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        const dt = self.t.utc();
        match self.format {
            Format.Rfc3339 => {
                dt.fmt(buf);
                buf.write_char('Z');
            },
            Format.Http => {
                write_day_and_date(buf, dt.date);
                buf.write_char(' ');
                write_clock(buf, dt.secs as i64, ':');
                buf.write_str(" GMT");
            },
            Format.Email => {
                write_day_and_date(buf, dt.date);
                buf.write_char(' ');
                write_clock(buf, dt.secs as i64, ':');
                buf.write_str(" +0000");
            },
            Format.Compact => {
                write_year(buf, dt.date.year());
                write_two(buf, dt.date.month());
                write_two(buf, dt.date.day());
                buf.write_char('T');
                write_clock(buf, dt.secs as i64, '\0');
                buf.write_char('Z');
            },
            Format.Unix => buf.write_i64(self.t.unix()),
        }
    }
}

/// Writes `Sat, 19 Dec 2026`.
fun write_day_and_date(buf: *mut core.FmtBuf, d: Date) {
    const day = d.weekday().index() as usize * 3;
    buf.write_str(DAY_NAMES[day..day + 3]);
    buf.write_str(", ");
    write_two(buf, d.day());
    buf.write_char(' ');
    const month = (d.month() - 1) as usize * 3;
    buf.write_str(MONTH_NAMES[month..month + 3]);
    buf.write_char(' ');
    write_year(buf, d.year());
}

/// Writes `t` in `format`.
fun format_timestamp(t: Timestamp, format: Format) -> String {
    const f = Formatted.{ t: t, format: format };
    return f"{f}";
}

/// Reads the parts of a moment from text, byte by byte.
struct TimeReader {
    b: []u8;
    at: usize;
    ok: bool;

    fun done(self: *Self) -> bool { return self.at >= self.b.len(); }

    fun peek(self: *Self) -> u8 {
        if self.done() {
            return 0;
        }
        return self.b[self.at];
    }

    /// Takes `c`, or fails.
    fun expect(self: *mut Self, c: u8) {
        if self.peek() != c {
            self.ok = false;
            return;
        }
        self.at += 1;
    }

    /// Takes exactly `n` digits.
    fun digits(self: *mut Self, n: usize) -> i64 {
        var value: i64 = 0;
        for _ <- 0..n {
            const c = self.peek();
            if c < 48 or c > 57 {
                self.ok = false;
                return 0;
            }
            value = value * 10 + (c - 48) as i64;
            self.at += 1;
        }
        return value;
    }

    /// Takes one of the three-letter names in `names`, and gives its index.
    fun name(self: *mut Self, names: str) -> i64 {
        if self.at + 3 > self.b.len() {
            self.ok = false;
            return 0;
        }
        const all = names as []u8;
        var i: usize = 0;
        for i * 3 < all.len() {
            if self.b[self.at] == all[i * 3] and self.b[self.at + 1] == all[i * 3 + 1] and
               self.b[self.at + 2] == all[i * 3 + 2] {
                self.at += 3;
                return i as i64;
            }
            i += 1;
        }
        self.ok = false;
        return 0;
    }

    /// Takes `HH:MM:SS` and gives seconds since midnight.
    fun clock(self: *mut Self) -> i64 {
        const h = self.digits(2);
        self.expect(58);
        const m = self.digits(2);
        self.expect(58);
        const s = self.digits(2);
        if h > 23 or m > 59 or s > 59 {
            self.ok = false;
        }
        return h * 3600 + m * 60 + s;
    }

    /// Takes a date, as three numbers that must make a day of the calendar.
    fun date(self: *mut Self, year: i64, month: i64, day: i64) -> i64 {
        if const Some(d) = Date.of(year, month, day) {
            return d.days();
        }
        self.ok = false;
        return 0;
    }
}

/// Reads `text` as a moment in `format`.
fun parse_timestamp(text: str, format: Format) -> Result![Timestamp, ParseError] {
    var r = TimeReader.{ b: text as []u8, at: 0, ok: true };
    var seconds: i64 = 0;
    var nanos: i64 = 0;
    match format {
        Format.Rfc3339 => {
            const year = r.digits(4);
            r.expect(45);
            const month = r.digits(2);
            r.expect(45);
            const day = r.digits(2);
            const days = r.date(year, month, day);
            if r.peek() == 116 or r.peek() == 32 {
                r.at += 1;
            } else {
                r.expect(84);
            }
            seconds = days * 86400 + r.clock();
            if r.ok and r.peek() == 46 {
                r.at += 1;
                var scale: i64 = 100000000;
                const start = r.at;
                for r.peek() >= 48 and r.peek() <= 57 {
                    if scale > 0 {
                        nanos += (r.peek() - 48) as i64 * scale;
                        scale /= 10;
                    }
                    r.at += 1;
                }
                if r.at == start {
                    r.ok = false;
                }
            }
            if r.peek() == 90 or r.peek() == 122 {
                r.at += 1;
            } else if r.peek() == 43 or r.peek() == 45 {
                const sign: i64 = if_negative(r.peek() == 45);
                r.at += 1;
                const hours = r.digits(2);
                r.expect(58);
                const minutes = r.digits(2);
                if hours > 23 or minutes > 59 {
                    r.ok = false;
                }
                seconds -= sign * (hours * 3600 + minutes * 60);
            } else {
                r.ok = false;
            }
        },
        Format.Http => {
            _ = r.name(DAY_NAMES);
            r.expect(44);
            r.expect(32);
            const day = r.digits(2);
            r.expect(32);
            const month = r.name(MONTH_NAMES) + 1;
            r.expect(32);
            const year = r.digits(4);
            r.expect(32);
            seconds = r.date(year, month, day) * 86400 + r.clock();
            r.expect(32);
            r.expect(71);
            r.expect(77);
            r.expect(84);
        },
        Format.Email => {
            // The day of the week may be left out, and the day of the month
            // may have one digit.
            if r.peek() >= 65 {
                _ = r.name(DAY_NAMES);
                r.expect(44);
                r.expect(32);
            }
            var day = r.digits(1);
            if r.peek() >= 48 and r.peek() <= 57 {
                day = day * 10 + r.digits(1);
            }
            r.expect(32);
            const month = r.name(MONTH_NAMES) + 1;
            r.expect(32);
            const year = r.digits(4);
            r.expect(32);
            seconds = r.date(year, month, day) * 86400 + r.clock();
            r.expect(32);
            if r.peek() == 43 or r.peek() == 45 {
                const sign: i64 = if_negative(r.peek() == 45);
                r.at += 1;
                const hours = r.digits(2);
                const minutes = r.digits(2);
                if minutes > 59 {
                    r.ok = false;
                }
                seconds -= sign * (hours * 3600 + minutes * 60);
            } else {
                _ = r.name("GMT");
            }
        },
        Format.Compact => {
            const year = r.digits(4);
            const month = r.digits(2);
            const day = r.digits(2);
            const days = r.date(year, month, day);
            r.expect(84);
            const h = r.digits(2);
            const m = r.digits(2);
            const s = r.digits(2);
            if h > 23 or m > 59 or s > 59 {
                r.ok = false;
            }
            seconds = days * 86400 + h * 3600 + m * 60 + s;
            r.expect(90);
        },
        Format.Unix => {
            var negative = false;
            if r.peek() == 45 {
                negative = true;
                r.at += 1;
            }
            const start = r.at;
            for r.peek() >= 48 and r.peek() <= 57 and r.at - start < 12 {
                seconds = seconds * 10 + (r.peek() - 48) as i64;
                r.at += 1;
            }
            if r.at == start {
                r.ok = false;
            }
            if negative {
                seconds = -seconds;
            }
        },
    }
    // A `Timestamp` reaches from 1677 to 2262.
    if not r.ok or not r.done() or seconds > 9223372035 or seconds < -9223372036 {
        return Result![Timestamp, ParseError].Err(ParseError.{ at: r.at });
    }
    return Result.Ok(Timestamp.from_unix_nanos(seconds * NANOS_PER_SECOND + nanos));
}

/// -1 for a minus sign, else 1.
fun if_negative(negative: bool) -> i64 {
    if negative {
        return -1;
    }
    return 1;
}
