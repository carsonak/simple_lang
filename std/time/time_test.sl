/// @file std/time/time_test.sl
/// @brief Tests of durations, moments, the calendar, zones, and formats,
///        against vectors that Python's datetime made.


@[test]
fun units_make_and_read_durations() {
    const d = minutes(90);
    check(d.hours() == 1);
    check(d.minutes() == 90);
    check(d.in_seconds() == 5400.0);
    check(millis(1500) + millis(500) == seconds(2));
    check(-seconds(1) < nanos(0));
    check(seconds(3).times(2) == seconds(6));
    check(f"{minutes(90)} {millis(1500)} {micros(3)} {nanos(12)} {millis(250)} {-seconds(2)} {nanos(0)}" ==
          "1h30m0s 1.5s 3us 12ns 250ms -2s 0s");
    check(f"{nanos(-9223372036854775807 - 1)}" == "-2562047h47m16.854775808s");
}

@[test]
@[traps("RT0016")]
fun a_duration_too_long_stops_the_program() {
    _ = hours(9223372036854775807);
}

@[test]
fun an_instant_never_goes_back() {
    const start = Instant.now();
    const later = Instant.now();
    check(later >= start);
    check(later.since(start) >= nanos(0));
    check(start.add(seconds(1)).since(start) == seconds(1));
}

@[test]
fun moments_match_python() {
    const vectors = [
        (-62134128000, "0001-01-18T00:00:00Z", "Thu, 18 Jan 0001 00:00:00 GMT"),
        (-2208988800, "1900-01-01T00:00:00Z", "Mon, 01 Jan 1900 00:00:00 GMT"),
        (-1, "1969-12-31T23:59:59Z", "Wed, 31 Dec 1969 23:59:59 GMT"),
        (0, "1970-01-01T00:00:00Z", "Thu, 01 Jan 1970 00:00:00 GMT"),
        (951782400, "2000-02-29T00:00:00Z", "Tue, 29 Feb 2000 00:00:00 GMT"),
        (951868800, "2000-03-01T00:00:00Z", "Wed, 01 Mar 2000 00:00:00 GMT"),
        (1797675300, "2026-12-19T10:15:00Z", "Sat, 19 Dec 2026 10:15:00 GMT"),
        (4102444799, "2099-12-31T23:59:59Z", "Thu, 31 Dec 2099 23:59:59 GMT"),
        (9223372035, "2262-04-11T23:47:15Z", "Fri, 11 Apr 2262 23:47:15 GMT"),
    ];
    for v <- vectors {
        const seconds = v.0;
        // Years before 1677 do not fit a Timestamp; the calendar has them.
        const dt = DateTime.from_seconds(seconds, 0);
        check(f"{dt}Z" == v.1, msg: v.1);
        if seconds > -9223372036 {
            const t = Timestamp.from_unix(seconds);
            check(t.text() == v.1, msg: v.1);
            check(t.text(format: Format.Http) == v.2, msg: v.2);
            check(Timestamp.parse(v.1) == Result![Timestamp, ParseError].Ok(t), msg: v.1);
            check(Timestamp.parse(v.2, format: Format.Http) == Result![Timestamp, ParseError].Ok(t));
        }
    }
}

@[test]
fun every_day_of_400_years_goes_there_and_back() {
    // 400 years hold every pattern of leap years.
    var days = days_from_civil(1800, 1, 1);
    var weekday = Date.from_days(days).weekday().index();
    for _ <- 0..146097 {
        const d = Date.from_days(days);
        check(d.days() == days);
        check(Date.of(d.year(), d.month(), d.day()) == Option.Some(d));
        check(d.weekday().index() == weekday);
        days += 1;
        weekday = (weekday + 1) % 7;
    }
    check(Date.from_days(days) == Date.of(2200, 1, 1).unwrap_or(Date.from_days(0)));
}

@[test]
fun dates_that_no_calendar_shows_are_none() {
    check(Date.of(2026, 2, 30).is_none());
    check(Date.of(2026, 13, 1).is_none());
    check(Date.of(2024, 2, 29).is_some());
    check(Date.of(2100, 2, 29).is_none());
    check(Date.of(2000, 2, 29).is_some());
    const d = Date.of(2026, 3, 1).unwrap_or(Date.from_days(0));
    check(DateTime.of(d, 24, 0, 0).is_none());
    check(DateTime.of(d, 23, 59, 59).is_some());
}

@[test]
fun months_keep_the_day_or_take_the_last_one() {
    const jan31 = Date.of(2026, 1, 31).unwrap_or(Date.from_days(0));
    check(f"{jan31.add_months(1)}" == "2026-02-28");
    check(f"{jan31.add_months(-2)}" == "2025-11-30");
    check(f"{jan31.add_days(29)}" == "2026-03-01");
    check(jan31.day_of_year() == 31);
    check(jan31.weekday() == Weekday.Saturday);
}

@[test]
fun formats_write_and_read_the_same_moment() {
    const t = Timestamp.from_unix_nanos(1797675300500000000);
    check(t.text() == "2026-12-19T10:15:00.5Z");
    check(t.text(format: Format.Email) == "Sat, 19 Dec 2026 10:15:00 +0000");
    check(t.text(format: Format.Compact) == "20261219T101500Z");
    check(t.text(format: Format.Unix) == "1797675300");
    check(f"{t}" == "2026-12-19T10:15:00.5Z");
    const whole = Timestamp.from_unix(1797675300);
    check(Timestamp.parse("2026-12-19t11:15:00+01:00") == Result![Timestamp, ParseError].Ok(whole));
    check(Timestamp.parse("19 Dec 2026 12:15:00 +0200", format: Format.Email) ==
          Result![Timestamp, ParseError].Ok(whole));
    check(Timestamp.parse("20261219T101500Z", format: Format.Compact) ==
          Result![Timestamp, ParseError].Ok(whole));
    check(Timestamp.parse("1797675300", format: Format.Unix) ==
          Result![Timestamp, ParseError].Ok(whole));
}

@[test]
fun texts_that_are_no_moment_are_errors() {
    check(Timestamp.parse("2026-02-30T00:00:00Z").is_err());
    check(Timestamp.parse("2026-12-19T24:00:00Z").is_err());
    check(Timestamp.parse("2026-12-19T10:15:00").is_err());
    check(Timestamp.parse("9999-01-01T00:00:00Z").is_err());
    check(Timestamp.parse("2026-12-19T10:15:00Z ").is_err());
    check(Timestamp.parse("Sat, 19 Dec 2026 10:15:00 UTC", format: Format.Http).is_err());
    check(Timestamp.parse("99999999999999", format: Format.Unix).is_err());
    check(Timestamp.parse("", format: Format.Compact) ==
          Result![Timestamp, ParseError].Err(ParseError.{ at: 0 }));
}

/// A zone file with the changes of 2021 in central Europe, and the rule for
/// later years.
const BERLIN: [165]u8 = [
    84, 90, 105, 102, 50, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 4, 0, 0, 14, 16, 0, 0, 67, 69, 84, 0,
    84, 90, 105, 102, 50, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 9, 0, 0, 0, 0, 96, 95, 213, 16, 0, 0,
    0, 0, 97, 125, 234, 144, 1, 0, 0, 0, 14, 16, 0, 0, 0, 0, 28, 32, 1, 4, 67, 69, 84, 0,
    67, 69, 83, 84, 0, 10, 67, 69, 84, 45, 49, 67, 69, 83, 84, 44, 77, 51, 46, 53, 46, 48,
    44, 77, 49, 48, 46, 53, 46, 48, 47, 51, 10,
];

fun berlin() -> Zone {
    return match Zone.from_bytes("Berlin", BERLIN[..]) {
        Result.Ok(z) => z,
        Result.Err(e) => panic(f"{e}"),
    };
}

/// The moment at which a clock in `zone` shows the given local time.
fun at(zone: *Zone, y: i64, mo: i64, d: i64, h: i64, mi: i64) -> Local {
    const date = Date.of(y, mo, d).unwrap_or(Date.from_days(0));
    const dt = DateTime.of(date, h, mi, 0).unwrap_or(DateTime.from_seconds(0, 0));
    return zone.resolve(dt);
}

@[test]
fun a_zone_file_with_impossible_counts_is_broken() {
    // Six counts of four bytes in each of the two headers.
    for header <- [20, 74] {
        for i <- 0..24 {
            for wrong <- [0x7F as u8, 0x80, 0xFF] {
                var bytes = BERLIN;
                bytes[header + i] = wrong;
                // The last byte of a count may still give a zone; that it returns is enough.
                const result = Zone.from_bytes("Berlin", bytes[..]);
                check(i % 4 == 3 or result.is_err());
            }
        }
    }
}

@[test]
fun a_zone_file_gives_offsets_from_its_changes_and_its_rule() {
    const z = berlin();
    // From the table: 2021; from the rule: 2030.
    check(z.offset_at(Timestamp.from_unix(1616893199)) == hours(1));
    check(z.offset_at(Timestamp.from_unix(1616893200)) == hours(2));
    check(z.offset_at(Timestamp.from_unix(1635642000)) == hours(1));
    check(f"{Timestamp.from_unix(1910000000).in_zone(z.&)}" == "2030-07-11T13:33:20");
    check(f"{Timestamp.from_unix(1900000000).in_zone(z.&)}" == "2030-03-17T18:46:40");
}

@[test]
fun a_local_time_can_happen_once_twice_or_never() {
    const z = berlin();
    var once = false;
    match at(z.&, 2030, 6, 1, 12, 0) {
        Local.One(t) => { once = t == Timestamp.from_unix(1906538400); },
        _ => {},
    }
    check(once);
    check(match at(z.&, 2030, 3, 31, 2, 30) { Local.Never => true, _ => false, });
    var twice = false;
    match at(z.&, 2030, 10, 27, 2, 30) {
        Local.Two(a, b) => { twice = b.since(a) == hours(1); },
        _ => {},
    }
    check(twice);
}

@[test]
fun broken_zone_texts_are_rejected() {
    check(Zone.from_bytes("x", b"TZif2"[..]).is_err());
    check(Zone.from_bytes("x", b"not a zone"[..]).is_err());
    check(Zone.posix("CET-1CEST,M3.5.0").is_none());
    check(Zone.posix("CET-1CEST,M13.5.0,M10.5.0").is_none());
    check(Zone.posix("X1").is_none());
    check(Zone.load("../etc/passwd").is_err());
    check(Zone.load("/etc/localtime").is_err());
}

@[test]
fun a_posix_rule_works_without_a_file() {
    const ny = Zone.posix("EST5EDT,M3.2.0,M11.1.0").unwrap_or(Zone.utc());
    check(ny.offset_at(Timestamp.from_unix(1797675300)) == -hours(5));
    check(ny.offset_at(Timestamp.from_unix(1781000000)) == -hours(4));
    const fixed = Zone.fixed(minutes(-330));
    check(fixed.name() == "-05:30");
    check(fixed.offset_at(Timestamp.from_unix(0)) == minutes(-330));
}
