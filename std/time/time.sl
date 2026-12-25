/// @file std/time/time.sl
/// @brief Lengths of time, a clock for measuring, and moments in the world.
///
/// `Instant` measures and never goes backwards; `Timestamp` is a moment in
/// UTC, from a clock that may be set. They cannot be mixed, so a clock that
/// was set never spoils a measurement.

import std.core;

extern "C" fun slang_rt_os_clock_ns() -> i64;
extern "C" fun slang_rt_os_wall_ns() -> i64;
@[suspends]
extern "C" fun slang_rt_time_sleep(duration_ns: i64);

/// The monotonic clock, in nanoseconds since some moment.
@[unsafe]
fun monotonic_ns() -> i64 { return slang_rt_os_clock_ns(); }

/// The world clock, in nanoseconds since 1970 in UTC.
@[unsafe]
fun wall_ns() -> i64 { return slang_rt_os_wall_ns(); }

pub const NANOS_PER_MICRO: i64 = 1000;
pub const NANOS_PER_MILLI: i64 = 1000000;
pub const NANOS_PER_SECOND: i64 = 1000000000;
pub const NANOS_PER_MINUTE: i64 = 60000000000;
pub const NANOS_PER_HOUR: i64 = 3600000000000;

/// A length of time, in nanoseconds; negative when it goes back. Made by
/// `nanos`, `micros`, `millis`, `seconds`, `minutes`, and `hours`, and read
/// with the methods of the same names, in whole units rounded towards zero.
/// There is no `days`: a day is not always 24 hours.
///
/// It reaches 292 years in both directions. What would be longer becomes the
/// longest, so a time limit that is too large never turns into one that is over.
@[derive(Ord)]
pub struct Duration {
    ns: i64;

    /// Whole nanoseconds.
    pub fun nanos(self: *Self) -> i64 { return self.ns; }
    /// Whole microseconds, rounded towards zero.
    pub fun micros(self: *Self) -> i64 { return self.ns / NANOS_PER_MICRO; }
    /// Whole milliseconds, rounded towards zero.
    pub fun millis(self: *Self) -> i64 { return self.ns / NANOS_PER_MILLI; }
    /// Whole seconds, rounded towards zero.
    pub fun seconds(self: *Self) -> i64 { return self.ns / NANOS_PER_SECOND; }
    /// Whole minutes, rounded towards zero.
    pub fun minutes(self: *Self) -> i64 { return self.ns / NANOS_PER_MINUTE; }
    /// Whole hours, rounded towards zero.
    pub fun hours(self: *Self) -> i64 { return self.ns / NANOS_PER_HOUR; }

    /// Seconds with their fraction.
    pub fun in_seconds(self: *Self) -> f64 {
        return self.ns as f64 / NANOS_PER_SECOND as f64;
    }

    /// `n` times this length.
    pub fun times(self: *Self, n: i64) -> Duration { return nanos_times(self.ns, n); }

    /// The same length, going forward.
    pub fun abs(self: *Self) -> Duration {
        if self.ns < 0 {
            return -self.*;
        }
        return self.*;
    }

    op +(self: *Self, other: *Self) -> Self { return Duration.{ ns: limited_add(self.ns, other.ns) }; }
    op -(self: *Self, other: *Self) -> Self { return Duration.{ ns: limited_sub(self.ns, other.ns) }; }
    op -(self: *Self) -> Self { return Duration.{ ns: limited_sub(0, self.ns) }; }

    pub fun repr(self: *Self, buf: *mut core.FmtBuf) {
        buf.write_str(f"time.nanos({self.ns})" as str);
    }

    /// Writes the length as `1.5s`, `250ms`, `3us`, `12ns`, or `1h30m0s`.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        var ns = self.ns;
        if ns == 0 {
            buf.write_str("0s");
            return;
        }
        if ns < 0 {
            buf.write_char('-');
            // The shortest duration has no positive twin; it is written in
            // parts that each fit.
            if ns == -9223372036854775807 - 1 {
                buf.write_str("2562047h47m16.854775808s");
                return;
            }
            ns = -ns;
        }
        if ns < NANOS_PER_MICRO {
            buf.write_i64(ns);
            buf.write_str("ns");
        } else if ns < NANOS_PER_MILLI {
            write_fraction(buf, ns, NANOS_PER_MICRO);
            buf.write_str("us");
        } else if ns < NANOS_PER_SECOND {
            write_fraction(buf, ns, NANOS_PER_MILLI);
            buf.write_str("ms");
        } else {
            if ns >= NANOS_PER_HOUR {
                buf.write_i64(ns / NANOS_PER_HOUR);
                buf.write_char('h');
            }
            if ns >= NANOS_PER_MINUTE {
                buf.write_i64(ns / NANOS_PER_MINUTE % 60);
                buf.write_char('m');
            }
            write_fraction(buf, ns % NANOS_PER_MINUTE, NANOS_PER_SECOND);
            buf.write_char('s');
        }
    }
}

/// Writes `value / unit` with the digits of the fraction that are not zero.
fun write_fraction(buf: *mut core.FmtBuf, value: i64, unit: i64) {
    buf.write_i64(value / unit);
    var rest = value % unit;
    if rest == 0 {
        return;
    }
    buf.write_char('.');
    var digit = unit / 10;
    for rest > 0 {
        buf.write_char((48 + rest / digit) as u8 as char);
        rest %= digit;
        digit /= 10;
    }
}

/// `a * b` nanoseconds, or the longest length in that direction.
fun nanos_times(a: i64, b: i64) -> Duration {
    if const Some(ns) = a.checked_mul(b) {
        return Duration.{ ns: ns };
    }
    return Duration.{ ns: limit_towards((a < 0) != (b < 0)) };
}

/// `n` nanoseconds.
pub fun nanos(n: i64) -> Duration { return Duration.{ ns: n }; }
/// `n` microseconds.
pub fun micros(n: i64) -> Duration { return nanos_times(n, NANOS_PER_MICRO); }
/// `n` milliseconds.
pub fun millis(n: i64) -> Duration { return nanos_times(n, NANOS_PER_MILLI); }
/// `n` seconds.
pub fun seconds(n: i64) -> Duration { return nanos_times(n, NANOS_PER_SECOND); }
/// `n` minutes.
pub fun minutes(n: i64) -> Duration { return nanos_times(n, NANOS_PER_MINUTE); }
/// `n` hours.
pub fun hours(n: i64) -> Duration { return nanos_times(n, NANOS_PER_HOUR); }

/// Lets other coroutines run for at least `duration`. Returns at once when it is not
/// above 0. Cancelling the coroutine ends its sleep.
@[unsafe]
pub fun sleep(duration: Duration) { slang_rt_time_sleep(duration.ns); }

/// `task.wait_timeout(limit)`: what the task returns if it ends in time, or else the
/// task itself, which goes on. The limit starts now; one that is not above 0 only looks.
pub fun wait_timeout![T](task: Task![T], limit: Duration) -> Result![T, Task![T]] {
    if task.is_done_within(limit.ns) { return Result![T, Task![T]].Ok(wait task); }
    return Result![T, Task![T]].Err(move task);
}

/// A point on a clock that never goes backwards, for measuring. It says
/// nothing about the time of day.
@[derive(Ord)]
pub struct Instant {
    ns: i64;

    /// Now.
    pub fun now() -> Instant { return Instant.{ ns: monotonic_ns() }; }

    /// The time since this instant.
    pub fun elapsed(self: *Self) -> Duration {
        return Duration.{ ns: monotonic_ns() - self.ns };
    }

    /// The time from `earlier` to this instant; negative when `earlier` is later.
    pub fun since(self: *Self, earlier: Instant) -> Duration {
        return Duration.{ ns: limited_sub(self.ns, earlier.ns) };
    }

    /// The instant `d` later.
    pub fun add(self: *Self, d: Duration) -> Instant {
        return Instant.{ ns: limited_add(self.ns, d.ns) };
    }
}

/// The first and the last second of a `Timestamp`: -9999-01-01 00:00:00 and
/// 9999-12-31 23:59:59 in UTC, the years of `Date`.
const FIRST_SECOND: i64 = -377705116800;
const LAST_SECOND: i64 = 253402300799;

/// A moment in the world, in UTC, with nanoseconds. Leap seconds are not
/// counted, as on Unix.
///
/// It reaches from the start of the year -9999 to the end of the year 9999. A
/// moment that would lie outside becomes the first or the last one, so that
/// "never expires" cannot turn into a date in the past.
@[derive(Ord)]
pub struct Timestamp {
    secs: i64; ///< Since 1970-01-01 00:00:00, rounded down.
    part: i32; ///< Nanoseconds after `secs`, 0 to 999999999.

    /// Now, by the system's clock, which can be set and so jump.
    pub fun now() -> Timestamp { return Timestamp.from_unix_nanos(wall_ns() as i128); }

    /// The moment `seconds` after 1970-01-01 00:00:00 UTC.
    pub fun from_unix(seconds: i64) -> Timestamp { return Timestamp.at(seconds, 0); }

    /// The moment `nanos` nanoseconds after 1970-01-01 00:00:00 UTC. An `i64`
    /// reaches only from 1677 to 2262, hence the wider type.
    pub fun from_unix_nanos(nanos: i128) -> Timestamp {
        const second = NANOS_PER_SECOND as i128;
        var whole = nanos / second;
        var part = nanos % second;
        if part < 0 {
            whole -= 1;
            part += second;
        }
        // Kept in range before it becomes an `i64`.
        if whole < FIRST_SECOND as i128 {
            return Timestamp.at(FIRST_SECOND, 0);
        }
        if whole > LAST_SECOND as i128 {
            return Timestamp.at(LAST_SECOND + 1, 0);
        }
        return Timestamp.at(whole as i64, part as i64);
    }

    /// The moment `part` nanoseconds, 0 to 999999999, after a second.
    fun at(seconds: i64, part: i64) -> Timestamp {
        if seconds < FIRST_SECOND {
            return Timestamp.{ secs: FIRST_SECOND, part: 0 };
        }
        if seconds > LAST_SECOND {
            return Timestamp.{ secs: LAST_SECOND, part: 999999999 };
        }
        return Timestamp.{ secs: seconds, part: part as i32 };
    }

    /// Whole seconds since 1970-01-01 00:00:00 UTC, rounded down.
    pub fun unix(self: *Self) -> i64 { return self.secs; }

    /// Nanoseconds since 1970-01-01 00:00:00 UTC.
    pub fun unix_nanos(self: *Self) -> i128 {
        return self.secs as i128 * NANOS_PER_SECOND as i128 + self.part as i128;
    }

    /// The moment `d` later.
    pub fun add(self: *Self, d: Duration) -> Timestamp {
        return Timestamp.from_unix_nanos(self.unix_nanos() + d.ns as i128);
    }

    /// The time from `earlier` to this moment, at most the longest `Duration`.
    pub fun since(self: *Self, earlier: Timestamp) -> Duration {
        const seconds = self.secs - earlier.secs;
        const part = (self.part - earlier.part) as i64;
        return nanos_times(seconds, NANOS_PER_SECOND) + Duration.{ ns: part };
    }

    /// The moment as text in `format`.
    pub fun text(self: *Self, format: Format = Format.Rfc3339) -> String {
        return format_timestamp(self.*, format);
    }

    /// Reads a moment written in `format`. One outside the years of a
    /// `Timestamp` is an error.
    pub fun parse(text: str, format: Format = Format.Rfc3339) -> Result![Timestamp, ParseError] {
        return parse_timestamp(text, format);
    }

    /// Writes the moment as RFC 3339, in UTC.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        const f = Formatted.{ t: self.*, format: Format.Rfc3339 };
        f.fmt(buf);
    }

    /// What a clock in UTC shows at this moment.
    pub fun utc(self: *Self) -> DateTime {
        return DateTime.from_seconds(self.secs, self.part as i64);
    }

    /// What a clock in `zone` shows at this moment.
    pub fun in_zone(self: *Self, zone: *Zone) -> DateTime {
        const offset = zone.offset_seconds(self.unix());
        return DateTime.from_seconds(self.secs + offset, self.part as i64);
    }
}

/// `a / b` rounded down, for `b > 0`.
fun floor_div(a: i64, b: i64) -> i64 {
    const q = a / b;
    if a % b < 0 {
        return q - 1;
    }
    return q;
}

/// The smallest or the largest `i64`.
fun limit_towards(negative: bool) -> i64 {
    if negative {
        return -9223372036854775807 - 1;
    }
    return 9223372036854775807;
}

/// `a + b`, or the limit that it would pass.
fun limited_add(a: i64, b: i64) -> i64 {
    return a.checked_add(b).unwrap_or(limit_towards(b < 0));
}

/// `a - b`, or the limit that it would pass.
fun limited_sub(a: i64, b: i64) -> i64 {
    return a.checked_sub(b).unwrap_or(limit_towards(b > 0));
}
