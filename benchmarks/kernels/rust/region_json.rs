//! Writes records as JSON, reads them back, summarises and sorts them, and
//! writes a checkpoint file.
use serde_json::Value;
use std::collections::HashMap;
use std::io::Write;

struct Summary {
    id: u64,
    score: i64,
    tag: String,
}

fn main() {
    let n: i64 = std::env::args()
        .nth(1)
        .map_or(200000, |t| t.parse().unwrap());
    let dir = std::env::var("TMPDIR").unwrap_or("/tmp".to_string());
    let path = std::env::args()
        .nth(2)
        .unwrap_or(format!("{dir}/region_json_bench.json"));

    {
        let file = std::fs::File::create(&path).unwrap();
        let mut w = std::io::BufWriter::new(file);
        let tags = ["alpha", "beta", "gamma"];
        w.write_all(b"[").unwrap();
        for i in 0..n {
            if i > 0 {
                w.write_all(b",").unwrap();
            }
            let record = serde_json::json!({"id": i, "score": (i * 37 + 13) % 1000,
                                            "tag": tags[(i % 3) as usize]});
            serde_json::to_writer(&mut w, &record).unwrap();
        }
        w.write_all(b"]").unwrap();
        w.flush().unwrap();
    }

    // A generic document, as the other languages read it.
    let text = std::fs::read_to_string(&path).unwrap();
    let doc: Value = serde_json::from_str(&text).unwrap();
    let mut counts: HashMap<String, i64> = HashMap::new();
    let mut summaries = Vec::new();
    for item in doc.as_array().unwrap() {
        let id = item.get("id").and_then(Value::as_i64).unwrap_or(0) as u64;
        let score = item.get("score").and_then(Value::as_i64).unwrap_or(0);
        let tag = item.get("tag").and_then(Value::as_str).unwrap_or("none");
        *counts.entry(tag.to_string()).or_insert(0) += 1;
        summaries.push(Summary {
            id,
            score,
            tag: tag.to_string(),
        });
    }
    summaries.sort_by(|a, b| b.score.cmp(&a.score));

    let (tmp, last) = (format!("{path}.chk.tmp"), format!("{path}.chk"));
    {
        let mut out = std::fs::File::create(&tmp).unwrap();
        if let Some(top) = summaries.first() {
            writeln!(
                out,
                "top=#{}({}:{}) tags={}",
                top.id,
                top.tag,
                top.score,
                counts.len()
            )
            .unwrap();
        }
    }
    std::fs::rename(&tmp, &last).unwrap();
    std::fs::OpenOptions::new()
        .append(true)
        .open(&last)
        .unwrap()
        .write_all(b"verified\n")
        .unwrap();
    std::fs::remove_file(&last).unwrap();
    std::fs::remove_file(&path).unwrap();

    let mut acc: u64 = 0;
    for s in &summaries {
        acc = acc.wrapping_mul(131).wrapping_add(s.id ^ s.score as u64);
    }
    println!("region_json count={} acc={acc:x}", summaries.len());
}
