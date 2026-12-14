import std.core;
import std.env;
import std.fs;
import std.io;
import std.json;
import std.collections as col;

struct RecordSummary {
    id: u64;
    score: i64;
    tag: str;
}

impl Display for RecordSummary {
    fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"#{self.id}({self.tag}:{self.score})");
    }
}

fun build_sample_payload(path: str, count: i64) -> Result![(), io.IoError] {
    var f = fs.File.create(path)?;
    var bw = io.BufWriter(f.&mut);
    var jw = json.JsonWriter(bw.&mut);

    jw.begin_array()?;
    for var i: i64; i < count; i += 1 {
        jw.begin_object()?;
        jw.key("id")?;
        jw.write_i64(i)?;
        jw.key("score")?;
        jw.write_i64((i * 37 + 13) % 1000)?;
        jw.key("tag")?;
        jw.write_str(if i % 3 == 0 { yield "alpha"; } elif i % 3 == 1 { yield "beta"; } else { yield "gamma"; })?;
        jw.end_object()?;
    }
    jw.end_array()?;
    jw.flush()?;
    f.set_permissions(fs.Permissions(0o644))?;
    return Result.Ok(());
}

fun process_batch(path: str) -> Result![(i64, u64), io.IoError] {
    var summaries: col.Vec![RecordSummary];
    var tag_counts: col.HashMap![str, i64];
    var top_scores: col.BinaryHeap![i64];

    // Named sized region: entire JSON DOM + temporary HashSet reclaim in O(1)
    region scratch[262_144] {
        const f = fs.File.open(path)?;
        var br = io.BufReader(f);
        const doc = json.parse_reader(br.&mut)?;

        var unique_tags: col.HashSet![str];
        if const json.JsonValue.Array(items) = doc {
            for item <- items {
                if const json.JsonValue.Object(obj) = item {
                    const id = obj.get("id").and_then(fun(v: *json.JsonValue) -> Option![i64] { return v.as_i64(); }).unwrap_or(0) as u64;
                    const score = obj.get("score").and_then(fun(v: *json.JsonValue) -> Option![i64] { return v.as_i64(); }).unwrap_or(0);
                    const tag = obj.get("tag").and_then(fun(v: *json.JsonValue) -> Option![str] { return v.as_str(); }).unwrap_or("none");

                    unique_tags.insert(tag);
                    top_scores.push(score);
                    const prev = tag_counts.get(tag).map(fun(p: *i64) -> i64 { return p.*; }).unwrap_or(0);
                    tag_counts.insert(tag, prev + 1);
                    summaries.push(RecordSummary.{ id: id, score: score, tag: tag });
                }
            }
        }
        // Static conversion constructor from HashSet -> Vec
        const tag_vec = col.Vec![str].from(unique_tags.&);
        // Open heterogeneous List with typed match
        var meta: col.List;
        meta.push(summaries.len() as i64);
        meta.push(tag_vec.len() as i64);
        meta.push("batch_ok");
        for entry <- meta {
            match entry {
                s: str => { println(f"meta_status={s}"); }
                _ => {}
            }
        }
    }

    summaries.sort_by(fun(a: *RecordSummary, b: *RecordSummary) -> Ordering {
        return b.score.cmp(a.score.&);
    });

    // Anonymous sized region for checkpoint serialization + fs manipulation
    region [65_536] {
        const tmp_out = f"{path}.chk.tmp";
        const final_out = f"{path}.chk";
        {
            var out = fs.File.create(tmp_out)?;
            out.write(f"top={summaries[0]:r}\n".as_bytes())?;
            out.truncate(64)?;
        }
        fs.rename(tmp_out, final_out)?;
        fs.append_all(final_out, "verified\n".as_bytes())?;
    }

    var acc: u64;
    for s <- summaries {
        acc = acc * 131 + (s.id ^ (s.score as u64));
    }
    return Result.Ok((summaries.len() as i64, acc));
}

fun main() -> Result![(), io.IoError] {
    const args = env.args();
    const n = if args.len() > 1 { yield i64.parse(args[1]).unwrap_or(5_000); } else { yield 5_000; };
    const path = "/tmp/slang_bench_region.json";

    build_sample_payload(path, n)?;
    const (count, acc) = process_batch(path)?;
    fs.remove(path)?;
    fs.remove(f"{path}.chk")?;

    println(f"bench_region_json count={count} acc={acc:x}");
    return Result.Ok(());
}
