/// @file std/time/zone.sl
/// @brief Time zones: UTC, fixed offsets, and the zones of the system's
///        zone files, with the rules that their last line gives for later
///        years.

import std.collections;
import std.core;
import std.env;
import std.fs;

/// Why a zone cannot be loaded.
@[derive(Ord)]
pub enum ZoneError {
    /// No zone of that name exists.
    Unknown,
    /// The zone file is not a zone file.
    Broken,

    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        match self.* {
            ZoneError.Unknown => buf.write_str("unknown time zone"),
            ZoneError.Broken => buf.write_str("broken time zone file"),
        }
    }
}

/// What a local time is in a zone, where clocks may be changed: one moment,
/// two (when clocks go back, the hour happens twice), or none (when they go
/// forward, the hour is skipped).
pub enum Local {
    One(Timestamp),
    Two(Timestamp, Timestamp),
    Never,
}

/// A day of the year in a POSIX zone rule.
struct RuleDay {
    kind: u8; ///< 0: `Jn`, day 1-365 without 29 February; 1: `n`, day 0-365; 2: `Mm.w.d`.
    month: i64;
    week: i64;
    day: i64;
    time: i64; ///< Seconds after midnight, local time, at which clocks change.

    /// The moment of the change in `year`, in seconds since 1970 on a clock
    /// that runs at `offset` from UTC.
    fun utc_seconds(self: *Self, year: i64, offset: i64) -> i64 {
        var days: i64 = 0;
        if self.kind == 0 {
            days = days_from_civil(year, 1, 1) + self.day - 1;
            if is_leap_year(year) and self.day > 59 {
                days += 1;
            }
        } else if self.kind == 1 {
            days = days_from_civil(year, 1, 1) + self.day;
        } else {
            const first = days_from_civil(year, self.month, 1);
            // Days of the week counted from Sunday, as POSIX does; 1970-01-01
            // was a Thursday.
            var weekday = (first + 4) % 7;
            if weekday < 0 {
                weekday += 7;
            }
            var to_day = (self.day - weekday) % 7;
            if to_day < 0 {
                to_day += 7;
            }
            days = first + to_day + (self.week - 1) * 7;
            const last = first + days_in_month(year, self.month) - 1;
            for days > last {
                days -= 7;
            }
        }
        return days * 86400 + self.time - offset;
    }
}

/// The rule of a POSIX `TZ` text, as `CET-1CEST,M3.5.0,M10.5.0/3`.
struct Rule {
    std_offset: i64; ///< Seconds east of UTC outside summer time.
    dst_offset: i64; ///< Seconds east of UTC in summer time.
    has_dst: bool;
    start: RuleDay;
    end: RuleDay;

    /// The offset at `t`, in seconds since 1970.
    fun offset_at(self: *Self, t: i64) -> i64 {
        if not self.has_dst {
            return self.std_offset;
        }
        const year = Date.from_days(floor_div(t + self.std_offset, 86400)).year();
        const start = self.start.utc_seconds(year, self.std_offset);
        const end = self.end.utc_seconds(year, self.dst_offset);
        if start < end {
            if t >= start and t < end {
                return self.dst_offset;
            }
            return self.std_offset;
        }
        // South of the equator summer time spans the new year.
        if t >= end and t < start {
            return self.std_offset;
        }
        return self.dst_offset;
    }
}

/// A time zone: the offsets from UTC that its clocks showed and show.
pub struct Zone {
    zone_name: String;
    times: collections.Vec![i64];   ///< Moments of the changes, in seconds since 1970.
    offsets: collections.Vec![i64]; ///< The offset from each change on.
    first: i64;                     ///< The offset before the first change.
    rule: Option![Rule];            ///< For moments after the last change.

    /// Coordinated Universal Time.
    pub fun utc() -> Zone { return Zone.fixed_seconds("UTC", 0); }

    /// A zone whose clocks are always `offset` ahead of UTC.
    pub fun fixed(offset: Duration) -> Zone {
        const seconds = offset.seconds();
        return Zone.fixed_seconds(f"{offset_text(seconds, true)}"[..], seconds);
    }

    fun fixed_seconds(name: str, seconds: i64) -> Zone {
        return Zone.{
            zone_name: String(name),
            times: collections.Vec![i64](),
            offsets: collections.Vec![i64](),
            first: seconds,
            rule: Option![Rule].None,
        };
    }

    /// The zone of the system: the one that `TZ` names, else `/etc/localtime`,
    /// else UTC.
    pub fun local() -> Zone {
        const tz = env.get("TZ");
        if const Some(value) = tz {
            var text = value[..];
            if text.len() > 0 and (text as []u8)[0] == 58 {
                text = text[1..];
            }
            if text.len() == 0 {
                return Zone.utc();
            }
            if const Ok(zone) = Zone.load(text) {
                return move zone;
            }
            if const Some(zone) = Zone.posix(text) {
                return move zone;
            }
            return Zone.utc();
        }
        if const Ok(zone) = Zone.from_file("Local", "/etc/localtime") {
            return move zone;
        }
        return Zone.utc();
    }

    /// The zone of that name in the system's zone files, as `Europe/Berlin`.
    pub fun load(name: str) -> Result![Zone, ZoneError] {
        if not is_zone_name(name) {
            return Result![Zone, ZoneError].Err(ZoneError.Unknown);
        }
        var dir = String("/usr/share/zoneinfo");
        if const Some(custom) = env.get("TZDIR") {
            dir = move custom;
        }
        return Zone.from_file(name, f"{dir}/{name}"[..]);
    }

    /// The zone that the bytes of a zone file (RFC 8536) describe.
    pub fun from_bytes(name: str, bytes: []u8) -> Result![Zone, ZoneError] {
        if const Some(zone) = parse_tzif(name, bytes) {
            return Result.Ok(move zone);
        }
        return Result![Zone, ZoneError].Err(ZoneError.Broken);
    }

    /// The zone of a POSIX `TZ` rule, as `CET-1CEST,M3.5.0,M10.5.0/3`.
    pub fun posix(rule: str) -> Option![Zone] {
        if const Some(r) = parse_rule(rule as []u8) {
            return Option.Some(Zone.{
                zone_name: String(rule),
                times: collections.Vec![i64](),
                offsets: collections.Vec![i64](),
                first: r.std_offset,
                rule: Option.Some(r),
            });
        }
        return Option![Zone].None;
    }

    /// The zone in the file at `path`.
    fun from_file(name: str, path: str) -> Result![Zone, ZoneError] {
        const read = fs.read_all(path);
        if const Ok(bytes) = read {
            return Zone.from_bytes(name, bytes[..]);
        }
        return Result![Zone, ZoneError].Err(ZoneError.Unknown);
    }

    /// The name of the zone, as it was loaded.
    pub fun name(self: *Self) -> str { return self.zone_name[..]; }

    /// How far the zone's clocks are ahead of UTC at `t`.
    pub fun offset_at(self: *Self, t: Timestamp) -> Duration {
        return seconds(self.offset_seconds(t.unix()));
    }

    fun offset_seconds(self: *Self, t: i64) -> i64 {
        const count = self.times.len();
        if count == 0 or t < self.times[0] {
            if count == 0 {
                if const Some(rule) = self.rule {
                    return rule.offset_at(t);
                }
            }
            return self.first;
        }
        if t >= self.times[count - 1] {
            if const Some(rule) = self.rule {
                return rule.offset_at(t);
            }
            return self.offsets[count - 1];
        }
        // The last change at or before `t`.
        var low: usize = 0;
        var high = count - 1;
        for low < high {
            const mid = (low + high + 1) / 2;
            if self.times[mid] <= t {
                low = mid;
            } else {
                high = mid - 1;
            }
        }
        return self.offsets[low];
    }

    /// The moments at which the zone's clocks show `dt`.
    pub fun resolve(self: *Self, dt: DateTime) -> Local {
        const local = dt.seconds();
        // A clock change moves the offset; the offsets a day before and a
        // day after are the ones that a moment near `local` can have.
        const before = self.offset_seconds(local - 86400);
        const after = self.offset_seconds(local + 86400);
        const nanos = dt.nanosecond() as i64;
        var first = local - before;
        var second = local - after;
        const first_ok = self.offset_seconds(first) == before;
        const second_ok = self.offset_seconds(second) == after and second != first;
        if not first_ok and not second_ok {
            return Local.Never;
        }
        if not first_ok or not second_ok {
            if second_ok {
                first = second;
            }
            return Local.One(Timestamp.from_unix_nanos(first * NANOS_PER_SECOND + nanos));
        }
        if second < first {
            const earlier = second;
            second = first;
            first = earlier;
        }
        return Local.Two(Timestamp.from_unix_nanos(first * NANOS_PER_SECOND + nanos),
                         Timestamp.from_unix_nanos(second * NANOS_PER_SECOND + nanos));
    }
}

/// Writes an offset as `+01:00`, or `+0100` without `colon`.
fun offset_text(seconds: i64, colon: bool) -> String {
    var s = seconds;
    var sign = "+";
    if s < 0 {
        sign = "-";
        s = -s;
    }
    const hours = s / 3600;
    const minutes = s / 60 % 60;
    if colon {
        return f"{sign}{hours:02}:{minutes:02}";
    }
    return f"{sign}{hours:02}{minutes:02}";
}

/// Reads `n` bytes at `at` as a big-endian signed number.
fun read_be(b: []u8, at: usize, n: usize) -> i64 {
    var value: u64 = 0;
    for i <- 0..n {
        value = (value << 8) | b[at + i] as u64;
    }
    // Sign-extend from `n` bytes.
    if n < 8 and b[at] >= 128 {
        value |= ~((1 as u64 << (n * 8) as u64) - 1);
    }
    return value as i64;
}

/// Reads a zone file (RFC 8536, versions 1 to 4).
fun parse_tzif(name: str, b: []u8) -> Option![Zone] {
    if b.len() < 44 or b[0] != 84 or b[1] != 90 or b[2] != 105 or b[3] != 102 {
        return Option![Zone].None;
    }
    const version = b[4];
    var at: usize = 0;
    var time_size: usize = 4;
    if version >= 50 {
        // Version 2 and later repeat the data with 64-bit times; the first
        // block, with 32-bit times, is skipped.
        const skip = block_size(b, 0, 4);
        if skip == 0 {
            return Option![Zone].None;
        }
        at = skip;
        time_size = 8;
    }
    if at + 44 > b.len() {
        return Option![Zone].None;
    }
    const isut = read_be(b, at + 20, 4) as usize;
    const isstd = read_be(b, at + 24, 4) as usize;
    const leaps = read_be(b, at + 28, 4) as usize;
    const count = read_be(b, at + 32, 4) as usize;
    const types = read_be(b, at + 36, 4) as usize;
    const chars = read_be(b, at + 40, 4) as usize;
    const size = block_size(b, at, time_size);
    if size == 0 or types == 0 {
        return Option![Zone].None;
    }
    const times_at = at + 44;
    const index_at = times_at + count * time_size;
    const types_at = index_at + count;
    var times = collections.Vec![i64]();
    var offsets = collections.Vec![i64]();
    for i <- 0..count {
        const kind = b[index_at + i] as usize;
        if kind >= types {
            return Option![Zone].None;
        }
        times.push(read_be(b, times_at + i * time_size, time_size));
        offsets.push(read_be(b, types_at + kind * 6, 4));
    }
    var rule = Option![Rule].None;
    var footer = size;
    if time_size == 8 and footer < b.len() and b[footer] == 10 {
        footer += 1;
        var end = footer;
        for end < b.len() and b[end] != 10 {
            end += 1;
        }
        if end < b.len() {
            rule = parse_rule(b[footer..end]);
        }
    }
    const unused = isut + isstd + leaps + chars;
    if unused > b.len() {
        return Option![Zone].None;
    }
    return Option.Some(Zone.{
        zone_name: String(name),
        times: move times,
        offsets: move offsets,
        first: read_be(b, types_at, 4),
        rule: move rule,
    });
}

/// The end of the data block whose header starts at `at`, or 0 when the
/// file is too short for it.
fun block_size(b: []u8, at: usize, time_size: usize) -> usize {
    if at + 44 > b.len() {
        return 0;
    }
    // Each count stands for at least a byte, so none can be larger than the file. The sum
    // of what they stand for then fits in a number.
    for i <- 0..6 as usize {
        const n = read_be(b, at + 20 + i * 4, 4);
        if n < 0 or n as usize > b.len() {
            return 0;
        }
    }
    const isut = read_be(b, at + 20, 4) as usize;
    const isstd = read_be(b, at + 24, 4) as usize;
    const leaps = read_be(b, at + 28, 4) as usize;
    const count = read_be(b, at + 32, 4) as usize;
    const types = read_be(b, at + 36, 4) as usize;
    const chars = read_be(b, at + 40, 4) as usize;
    const end = at + 44 + count * time_size + count + types * 6 + chars +
                leaps * (time_size + 4) + isstd + isut;
    if end > b.len() {
        return 0;
    }
    return end;
}

/// Reads a POSIX `TZ` rule, as `EST5EDT,M3.2.0,M11.1.0`.
fun parse_rule(text: []u8) -> Option![Rule] {
    var r = RuleReader.{ b: text, at: 0, ok: true };
    r.name();
    const std_offset = -r.offset();
    if not r.ok or std_offset < -86400 * 2 or std_offset > 86400 * 2 {
        return Option![Rule].None;
    }
    const none = RuleDay.{ kind: 1, month: 0, week: 0, day: 0, time: 0 };
    if r.done() {
        return Option.Some(Rule.{
            std_offset: std_offset, dst_offset: std_offset, has_dst: false,
            start: none, end: none,
        });
    }
    r.name();
    var dst_offset = std_offset + 3600;
    if not r.done() and not r.at_char(',') {
        dst_offset = -r.offset();
    }
    // Without dates, the rule of the United States is meant.
    var start = RuleDay.{ kind: 2, month: 3, week: 2, day: 0, time: 7200 };
    var end = RuleDay.{ kind: 2, month: 11, week: 1, day: 0, time: 7200 };
    if r.at_char(',') {
        r.at += 1;
        start = r.day();
        if not r.at_char(',') {
            return Option![Rule].None;
        }
        r.at += 1;
        end = r.day();
    }
    if not r.ok or not r.done() {
        return Option![Rule].None;
    }
    return Option.Some(Rule.{
        std_offset: std_offset, dst_offset: dst_offset, has_dst: true, start: start, end: end,
    });
}

/// Reads the parts of a POSIX `TZ` rule.
struct RuleReader {
    b: []u8;
    at: usize;
    ok: bool;

    fun done(self: *Self) -> bool { return self.at >= self.b.len(); }

    fun at_char(self: *Self, c: char) -> bool {
        return not self.done() and self.b[self.at] as char == c;
    }

    /// Skips a zone abbreviation: letters, or anything within `<` and `>`.
    fun name(self: *mut Self) {
        if self.at_char('<') {
            for not self.done() and not self.at_char('>') {
                self.at += 1;
            }
            if self.done() {
                self.ok = false;
                return;
            }
            self.at += 1;
            return;
        }
        const start = self.at;
        for not self.done() and is_letter(self.b[self.at]) {
            self.at += 1;
        }
        if self.at - start < 3 {
            self.ok = false;
        }
    }

    /// Reads `[+-]hh[:mm[:ss]]` as seconds; POSIX counts west as positive.
    fun offset(self: *mut Self) -> i64 {
        var sign: i64 = 1;
        if self.at_char('+') {
            self.at += 1;
        } else if self.at_char('-') {
            sign = -1;
            self.at += 1;
        }
        var total = self.number() * 3600;
        if self.at_char(':') {
            self.at += 1;
            total += self.number() * 60;
            if self.at_char(':') {
                self.at += 1;
                total += self.number();
            }
        }
        return sign * total;
    }

    fun number(self: *mut Self) -> i64 {
        var value: i64 = 0;
        const start = self.at;
        for not self.done() and self.b[self.at] >= 48 and self.b[self.at] <= 57 and
            self.at - start < 4 {
            value = value * 10 + (self.b[self.at] - 48) as i64;
            self.at += 1;
        }
        if self.at == start {
            self.ok = false;
        }
        return value;
    }

    /// Reads `Jn`, `n`, or `Mm.w.d`, with an optional `/time`.
    fun day(self: *mut Self) -> RuleDay {
        var out = RuleDay.{ kind: 1, month: 0, week: 0, day: 0, time: 7200 };
        if self.at_char('J') {
            self.at += 1;
            out.kind = 0;
            out.day = self.number();
            if out.day < 1 or out.day > 365 {
                self.ok = false;
            }
        } else if self.at_char('M') {
            self.at += 1;
            out.kind = 2;
            out.month = self.number();
            if not self.at_char('.') {
                self.ok = false;
                return out;
            }
            self.at += 1;
            out.week = self.number();
            if not self.at_char('.') {
                self.ok = false;
                return out;
            }
            self.at += 1;
            out.day = self.number();
            if out.month < 1 or out.month > 12 or out.week < 1 or out.week > 5 or out.day > 6 {
                self.ok = false;
            }
        } else {
            out.day = self.number();
            if out.day > 365 {
                self.ok = false;
            }
        }
        if self.at_char('/') {
            self.at += 1;
            out.time = self.offset();
        }
        return out;
    }
}

/// Whether `name` can name a zone file: not empty, not absolute, and with no
/// `..` part that would leave the zone directory.
fun is_zone_name(name: str) -> bool {
    const b = name as []u8;
    if b.len() == 0 or b[0] == 47 {
        return false;
    }
    for i <- 1..b.len() {
        if b[i] == 46 and b[i - 1] == 46 {
            return false;
        }
    }
    return true;
}

fun is_letter(c: u8) -> bool { return (c >= 65 and c <= 90) or (c >= 97 and c <= 122); }
