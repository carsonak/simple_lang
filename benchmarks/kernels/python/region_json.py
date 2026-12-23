"""Writes records as JSON, reads them back, sums them up, and writes a checkpoint file."""

import json
import os
import sys


def main():
    """Does all of it, for as many records as the command line says."""
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 200000
    path = (
        sys.argv[2]
        if len(sys.argv) > 2
        else os.path.join(os.environ.get("TMPDIR", "/tmp"), "region_json_bench.json")
    )
    tags = ("alpha", "beta", "gamma")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(
            [{"id": i, "score": (i * 37 + 13) % 1000, "tag": tags[i % 3]} for i in range(n)],
            f,
            separators=(",", ":"),
        )

    with open(path, encoding="utf-8") as f:
        doc = json.load(f)

    counts = {}
    summaries = []
    for item in doc:
        tag = item.get("tag", "none")
        counts[tag] = counts.get(tag, 0) + 1
        summaries.append((item.get("id", 0), item.get("score", 0), tag))

    summaries.sort(key=lambda s: -s[1])
    tmp, final = path + ".chk.tmp", path + ".chk"
    with open(tmp, "w", encoding="utf-8") as out:
        if summaries:
            i, score, tag = summaries[0]
            out.write(f"top=#{i}({tag}:{score}) tags={len(counts)}\n")

    os.rename(tmp, final)
    with open(final, "a", encoding="utf-8") as out:
        out.write("verified\n")

    os.remove(final)
    os.remove(path)
    acc = 0
    for i, score, _ in summaries:
        acc = (acc * 131 + (i ^ score)) & 0xFFFFFFFFFFFFFFFF

    print(f"region_json count={len(summaries)} acc={acc:x}")


main()
