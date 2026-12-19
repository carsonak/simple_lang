/// Writes records as JSON, reads them back inside a region, summarises and
/// sorts them, and writes a checkpoint file.
import std.collections as col;
import std.env;
import std.fs;
import std.io;
import std.json;

struct RecordSummary {
    id: u64;
    score: i64;
    tag: String;
}

/// Why the benchmark stopped.
enum Failure {
    Io(io.IoError),
    Json(json.JsonError),
}

fun from_io(e: io.IoError) -> Failure { return Failure.Io(e); }
fun from_json(e: json.JsonError) -> Failure { return Failure.Json(e); }

fun build_sample_payload(path: str, count: i64) -> Result![(), Failure] {
    var f = fs.File.create(path).map_err(from_io)?;
    var bw = io.BufWriter(f.&mut);
    var jw = json.JsonWriter(bw.&mut);
    jw.begin_array().map_err(from_io)?;
    for i <- 0..count {
        const tag = if i % 3 == 0 { yield "alpha"; } else if i % 3 == 1 { yield "beta"; } else { yield "gamma"; };
        jw.begin_object().map_err(from_io)?;
        jw.field("id", i).map_err(from_io)?;
        jw.field("score", (i * 37 + 13) % 1000).map_err(from_io)?;
        jw.field("tag", tag).map_err(from_io)?;
        jw.end_object().map_err(from_io)?;
    }
    jw.end_array().map_err(from_io)?;
    jw.flush().map_err(from_io)?;
    return Result.Ok(());
}

fun process_batch(path: str) -> Result![(i64, u64), Failure] {
    var summaries = col.Vec![RecordSummary]();
    var tag_counts = col.HashMap![String, i64]();
    var distinct: usize = 0;

    // The whole document lives in the region and goes at once at its end.
    region scratch(cap: 262_144) {
        var f = fs.File.open(path).map_err(from_io)?;
        var br = io.BufReader(f.&mut);
        const doc = json.parse_reader@(region: scratch)(br.&mut).map_err(from_json)?;
        if const Option.Some(items) = doc.as_array() {
            for item <- items {
                const id = item.get("id").and_then(fun(v: *json.JsonValue) -> Option![i64] { return v.as_i64(); }).unwrap_or(0) as u64;
                const score = item.get("score").and_then(fun(v: *json.JsonValue) -> Option![i64] { return v.as_i64(); }).unwrap_or(0);
                const tag = item.get("tag").and_then(fun(v: *json.JsonValue) -> Option![str] { return v.as_str(); }).unwrap_or("none");
                const prev = tag_counts.get(tag).map(fun(p: *i64) -> i64 { return p.*; }).unwrap_or(0);
                if prev == 0 {
                    distinct += 1;
                }
                _ = tag_counts.insert(String(tag), prev + 1);
                summaries.push(RecordSummary.{ id: id, score: score, tag: String(tag) });
            }
        }
    }

    col.sort_by(summaries[..], fun(a: *RecordSummary, b: *RecordSummary) -> Ordering {
        return b.score <=> a.score;
    });

    const tmp_out = f"{path}.chk.tmp";
    const final_out = f"{path}.chk";
    {
        var out = fs.File.create(tmp_out[..]).map_err(from_io)?;
        if summaries.len() > 0 {
            const top = summaries[0].&;
            out.write_str(f"top=#{top.id}({top.tag}:{top.score}) tags={distinct}\n"[..]).map_err(from_io)?;
        }
    }
    fs.rename(tmp_out[..], final_out[..]).map_err(from_io)?;
    fs.append_all(final_out[..], "verified\n" as []u8).map_err(from_io)?;
    fs.remove(final_out[..]).map_err(from_io)?;

    var acc: u64 = 0;
    for s <- summaries {
        acc = acc.wrapping_mul(131).wrapping_add(s.id ^ (s.score as u64));
    }
    return Result.Ok((summaries.len() as i64, acc));
}

fun main() -> i64 {
    const n = i64.from_str(env.arg(1).unwrap_or("200000")).unwrap_or(200000);
    // In the temporary directory unless named.
    const dir = env.get("TMPDIR").unwrap_or(String("/tmp"));
    const default_path = f"{dir}/region_json_bench.json";
    const path = env.arg(2).unwrap_or(default_path[..]);
    var result = build_sample_payload(path, n);
    var out: (i64, u64) = (0, 0);
    if result.is_ok() {
        match process_batch(path) {
            Result.Ok(pair) => { out = pair; },
            Result.Err(e) => { result = Result.Err(e); },
        }
    }
    _ = fs.remove(path);
    if result.is_err() {
        eprintln("region_json failed");
        return 1;
    }
    println(f"region_json count={out.0} acc={out.1:x}");
    return 0;
}
