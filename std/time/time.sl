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
    pub fun times(self: *Self, n: i64) -> Duration { return Duration.{ ns: self.ns * n }; }

    /// The same length, going forward.
    pub fun abs(self: *Self) -> Duration {
        if self.ns < 0 {
            return Duration.{ ns: -self.ns };
        }
        return self.*;
    }

    op +(self: *Self, other: *Self) -> Self { return Duration.{ ns: self.ns + other.ns }; }
    op -(self: *Self, other: *Self) -> Self { return Duration.{ ns: self.ns - other.ns }; }
    op -(self: *Self) -> Self { return Duration.{ ns: -self.ns }; }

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

/// `n` nanoseconds.
pub fun nanos(n: i64) -> Duration { return Duration.{ ns: n }; }
/// `n` microseconds.
pub fun micros(n: i64) -> Duration { return Duration.{ ns: n * NANOS_PER_MICRO }; }
/// `n` milliseconds.
pub fun millis(n: i64) -> Duration { return Duration.{ ns: n * NANOS_PER_MILLI }; }
/// `n` seconds.
pub fun seconds(n: i64) -> Duration { return Duration.{ ns: n * NANOS_PER_SECOND }; }
/// `n` minutes.
pub fun minutes(n: i64) -> Duration { return Duration.{ ns: n * NANOS_PER_MINUTE }; }
/// `n` hours.
pub fun hours(n: i64) -> Duration { return Duration.{ ns: n * NANOS_PER_HOUR }; }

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
        return Duration.{ ns: self.ns - earlier.ns };
    }

    /// The instant `d` later.
    pub fun add(self: *Self, d: Duration) -> Instant { return Instant.{ ns: self.ns + d.ns }; }
}

/// A moment in the world, in UTC, with nanoseconds. Leap seconds are not
/// counted, as on Unix.
@[derive(Ord)]
pub struct Timestamp {
    ns: i64;

    /// Now, by the system's clock, which can be set and so jump.
    pub fun now() -> Timestamp { return Timestamp.{ ns: wall_ns() }; }

    /// The moment `seconds` after 1970-01-01 00:00:00 UTC.
    pub fun from_unix(seconds: i64) -> Timestamp {
        return Timestamp.{ ns: seconds * NANOS_PER_SECOND };
    }

    /// The moment `nanos` nanoseconds after 1970-01-01 00:00:00 UTC.
    pub fun from_unix_nanos(nanos: i64) -> Timestamp { return Timestamp.{ ns: nanos }; }

    /// Whole seconds since 1970-01-01 00:00:00 UTC, rounded down.
    pub fun unix(self: *Self) -> i64 { return floor_div(self.ns, NANOS_PER_SECOND); }

    /// Nanoseconds since 1970-01-01 00:00:00 UTC.
    pub fun unix_nanos(self: *Self) -> i64 { return self.ns; }

    /// The moment `d` later.
    pub fun add(self: *Self, d: Duration) -> Timestamp {
        return Timestamp.{ ns: self.ns + d.ns };
    }

    /// The time from `earlier` to this moment.
    pub fun since(self: *Self, earlier: Timestamp) -> Duration {
        return Duration.{ ns: self.ns - earlier.ns };
    }

    /// The moment as text in `format`.
    pub fun text(self: *Self, format: Format = Format.Rfc3339) -> String {
        return format_timestamp(self.*, format);
    }

    /// Reads a moment written in `format`. A `Timestamp` reaches from the
    /// year 1677 to 2262; other years are an error.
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
        return DateTime.from_seconds(self.unix(), floor_mod(self.ns, NANOS_PER_SECOND));
    }

    /// What a clock in `zone` shows at this moment.
    pub fun in_zone(self: *Self, zone: *Zone) -> DateTime {
        const offset = zone.offset_seconds(self.unix());
        return DateTime.from_seconds(self.unix() + offset, floor_mod(self.ns, NANOS_PER_SECOND));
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

/// `a % b` between 0 and `b - 1`, for `b > 0`.
fun floor_mod(a: i64, b: i64) -> i64 {
    const r = a % b;
    if r < 0 {
        return r + b;
    }
    return r;
}
