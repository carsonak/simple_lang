/// @file std/time/calendar.sl
/// @brief What a calendar and a clock show, without a zone: `Date`,
///        `DateTime`, and `Weekday`.

import std.core;

/// A day of the week.
@[derive(Ord)]
pub enum Weekday {
    Monday,
    Tuesday,
    Wednesday,
    Thursday,
    Friday,
    Saturday,
    Sunday,

    /// The English name, such as `Monday`.
    pub fun name(self: *Self) -> str {
        return match self.* {
            Weekday.Monday => "Monday",
            Weekday.Tuesday => "Tuesday",
            Weekday.Wednesday => "Wednesday",
            Weekday.Thursday => "Thursday",
            Weekday.Friday => "Friday",
            Weekday.Saturday => "Saturday",
            Weekday.Sunday => "Sunday",
        };
    }

    /// 0 for Monday up to 6 for Sunday.
    pub fun index(self: *Self) -> i64 {
        return match self.* {
            Weekday.Monday => 0,
            Weekday.Tuesday => 1,
            Weekday.Wednesday => 2,
            Weekday.Thursday => 3,
            Weekday.Friday => 4,
            Weekday.Saturday => 5,
            Weekday.Sunday => 6,
        };
    }

    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) { buf.write_str(self.name()); }
}

/// The day with index `i`, 0 for Monday.
fun weekday_of(i: i64) -> Weekday {
    return match i {
        0 => Weekday.Monday,
        1 => Weekday.Tuesday,
        2 => Weekday.Wednesday,
        3 => Weekday.Thursday,
        4 => Weekday.Friday,
        5 => Weekday.Saturday,
        _ => Weekday.Sunday,
    };
}

/// Whether `year` has a 29 February.
pub fun is_leap_year(year: i64) -> bool {
    return year % 4 == 0 and (year % 100 != 0 or year % 400 == 0);
}

/// The number of days of a month, 1 to 12.
pub fun days_in_month(year: i64, month: i64) -> i64 {
    if month == 2 {
        if is_leap_year(year) {
            return 29;
        }
        return 28;
    }
    if month == 4 or month == 6 or month == 9 or month == 11 {
        return 30;
    }
    return 31;
}

/// Days from 1970-01-01 to the date, negative before it. The calendar is the
/// Gregorian one, also before it was used.
fun days_from_civil(year: i64, month: i64, day: i64) -> i64 {
    // Years start in March, so that the leap day is the last day of a year.
    var y = year;
    if month <= 2 {
        y -= 1;
    }
    var era = y / 400;
    if y < 0 and y % 400 != 0 {
        era -= 1;
    }
    const year_of_era = y - era * 400;
    var m = month - 3;
    if month <= 2 {
        m = month + 9;
    }
    const day_of_year = (153 * m + 2) / 5 + day - 1;
    const day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

/// -9999-01-01 and 9999-12-31, in days after 1970-01-01.
const FIRST_DAY: i64 = -4371587;
const LAST_DAY: i64 = 2932896;

/// A day of the calendar, from the year -9999 up to 9999.
@[derive(Ord)]
pub struct Date {
    y: i32;
    m: u8;
    d: u8;

    /// The date, or `None` when the month has no such day, as 30 February.
    pub fun of(year: i64, month: i64, day: i64) -> Option![Date] {
        if year < -9999 or year > 9999 or month < 1 or month > 12 or day < 1 or
           day > days_in_month(year, month) {
            return Option![Date].None;
        }
        return Option.Some(Date.{ y: year as i32, m: month as u8, d: day as u8 });
    }

    /// The date `days` after 1970-01-01. Beyond the years -9999 to 9999 it is
    /// the first or the last date.
    pub fun from_days(days: i64) -> Date {
        if days < FIRST_DAY {
            return Date.of_day(FIRST_DAY);
        }
        if days > LAST_DAY {
            return Date.of_day(LAST_DAY);
        }
        return Date.of_day(days);
    }

    /// The date of a day near the years of a `Date`. A clock in a zone may show
    /// a day more than UTC does.
    fun of_day(days: i64) -> Date {
        const z = days + 719468;
        var era = z / 146097;
        if z < 0 and z % 146097 != 0 {
            era -= 1;
        }
        const day_of_era = z - era * 146097;
        const year_of_era =
            (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
        const day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
        const mp = (5 * day_of_year + 2) / 153;
        const day = day_of_year - (153 * mp + 2) / 5 + 1;
        var month = mp + 3;
        if mp >= 10 {
            month = mp - 9;
        }
        var year = year_of_era + era * 400;
        if month <= 2 {
            year += 1;
        }
        return Date.{ y: year as i32, m: month as u8, d: day as u8 };
    }

    pub fun year(self: *Self) -> i64 { return self.y as i64; }
    /// 1 for January up to 12.
    pub fun month(self: *Self) -> i64 { return self.m as i64; }
    pub fun day(self: *Self) -> i64 { return self.d as i64; }

    /// Days from 1970-01-01, negative before it.
    pub fun days(self: *Self) -> i64 {
        return days_from_civil(self.y as i64, self.m as i64, self.d as i64);
    }

    pub fun weekday(self: *Self) -> Weekday {
        // 1970-01-01 was a Thursday.
        var i = (self.days() + 3) % 7;
        if i < 0 {
            i += 7;
        }
        return weekday_of(i);
    }

    /// 1 for 1 January up to 365 or 366.
    pub fun day_of_year(self: *Self) -> i64 {
        return self.days() - days_from_civil(self.y as i64, 1, 1) + 1;
    }

    /// The date `n` days later; earlier for a negative `n`.
    pub fun add_days(self: *Self, n: i64) -> Date {
        return Date.from_days(limited_add(self.days(), n));
    }

    /// The same day `n` months later. A day that the month lacks becomes its
    /// last day: one month after 31 January is the end of February.
    pub fun add_months(self: *Self, n: i64) -> Date {
        const months = limited_add(self.y as i64 * 12 + (self.m as i64 - 1), n);
        var year = months / 12;
        var month = months % 12;
        if month < 0 {
            month += 12;
            year -= 1;
        }
        month += 1;
        if year < -9999 {
            return Date.from_days(FIRST_DAY);
        }
        if year > 9999 {
            return Date.from_days(LAST_DAY);
        }
        var day = self.d as i64;
        const last = days_in_month(year, month);
        if day > last {
            day = last;
        }
        return Date.{ y: year as i32, m: month as u8, d: day as u8 };
    }

    /// Writes the date as `2026-12-19`.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        write_year(buf, self.y as i64);
        buf.write_char('-');
        write_two(buf, self.m as i64);
        buf.write_char('-');
        write_two(buf, self.d as i64);
    }
}

/// A date with the time of day, without a zone.
@[derive(Ord)]
pub struct DateTime {
    pub date: Date;
    secs: i32;  ///< Seconds since midnight.
    nanos: i32; ///< Nanoseconds of the second.

    /// The moment, or `None` for a time that no clock shows, as 24:00.
    pub fun of(date: Date, hour: i64, minute: i64, second: i64) -> Option![DateTime] {
        return DateTime.of_nanos(date, hour, minute, second, 0);
    }

    /// The moment with nanoseconds, or `None` for a time that no clock shows.
    pub fun of_nanos(date: Date, hour: i64, minute: i64, second: i64, nanos: i64)
        -> Option![DateTime] {
        if hour < 0 or hour > 23 or minute < 0 or minute > 59 or second < 0 or second > 59 or
           nanos < 0 or nanos > 999999999 {
            return Option![DateTime].None;
        }
        return Option.Some(DateTime.{
            date: date,
            secs: (hour * 3600 + minute * 60 + second) as i32,
            nanos: nanos as i32,
        });
    }

    /// The moment `seconds` and `nanos` after 1970-01-01 00:00:00 on a clock.
    fun from_seconds(seconds: i64, nanos: i64) -> DateTime {
        var days = seconds / 86400;
        var rest = seconds % 86400;
        if rest < 0 {
            rest += 86400;
            days -= 1;
        }
        return DateTime.{ date: Date.of_day(days), secs: rest as i32, nanos: nanos as i32 };
    }

    /// Seconds after 1970-01-01 00:00:00 on the same clock.
    fun seconds(self: *Self) -> i64 { return self.date.days() * 86400 + self.secs as i64; }

    /// The moment at which a clock in UTC shows this.
    pub fun at_utc(self: *Self) -> Timestamp {
        return Timestamp.at(self.seconds(), self.nanos as i64);
    }

    pub fun hour(self: *Self) -> i64 { return self.secs as i64 / 3600; }
    pub fun minute(self: *Self) -> i64 { return self.secs as i64 / 60 % 60; }
    pub fun second(self: *Self) -> i64 { return self.secs as i64 % 60; }
    pub fun nanosecond(self: *Self) -> i64 { return self.nanos as i64; }

    /// Writes the moment as `2026-12-19T10:15:00`, with a fraction of the
    /// second when there is one.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        self.date.fmt(buf);
        buf.write_char('T');
        write_clock(buf, self.secs as i64, ':');
        write_nanos(buf, self.nanos as i64);
    }
}

/// Writes a year with at least four digits.
fun write_year(buf: *mut core.FmtBuf, year: i64) {
    var y = year;
    if y < 0 {
        buf.write_char('-');
        y = -y;
    }
    if y < 1000 {
        buf.write_char('0');
    }
    if y < 100 {
        buf.write_char('0');
    }
    if y < 10 {
        buf.write_char('0');
    }
    buf.write_i64(y);
}

/// Writes a number below 100 with two digits.
fun write_two(buf: *mut core.FmtBuf, n: i64) {
    buf.write_char((48 + n / 10) as u8 as char);
    buf.write_char((48 + n % 10) as u8 as char);
}

/// Writes seconds since midnight as `10:15:00`, or `101500` with no separator.
fun write_clock(buf: *mut core.FmtBuf, secs: i64, separator: char) {
    write_two(buf, secs / 3600);
    if separator != '\0' {
        buf.write_char(separator);
    }
    write_two(buf, secs / 60 % 60);
    if separator != '\0' {
        buf.write_char(separator);
    }
    write_two(buf, secs % 60);
}

/// Writes `.5` or `.000001` for nanoseconds that are not zero.
fun write_nanos(buf: *mut core.FmtBuf, nanos: i64) {
    if nanos == 0 {
        return;
    }
    buf.write_char('.');
    var rest = nanos;
    var digit: i64 = 100000000;
    for rest > 0 {
        buf.write_char((48 + rest / digit) as u8 as char);
        rest %= digit;
        digit /= 10;
    }
}
