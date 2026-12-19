// Writes records as JSON, reads them back, summarises and sorts them, and
// writes a checkpoint file.
package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
	"sort"
	"strconv"
)

type record struct {
	ID    int64  `json:"id"`
	Score int64  `json:"score"`
	Tag   string `json:"tag"`
}

func must(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, "region_json failed:", err)
		os.Exit(1)
	}
}

func main() {
	n := int64(200000)
	if len(os.Args) > 1 {
		n, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	dir := os.Getenv("TMPDIR")
	if dir == "" {
		dir = "/tmp"
	}
	path := dir + "/region_json_bench.json"
	if len(os.Args) > 2 {
		path = os.Args[2]
	}

	f, err := os.Create(path)
	must(err)
	w := bufio.NewWriter(f)
	tags := []string{"alpha", "beta", "gamma"}
	w.WriteString("[")
	for i := int64(0); i < n; i++ {
		if i > 0 {
			w.WriteString(",")
		}
		b, _ := json.Marshal(record{i, (i*37 + 13) % 1000, tags[i%3]})
		w.Write(b)
	}
	w.WriteString("]")
	must(w.Flush())
	must(f.Close())

	// A generic document, as the other languages read it.
	data, err := os.ReadFile(path)
	must(err)
	var doc []map[string]any
	must(json.Unmarshal(data, &doc))
	counts := map[string]int64{}
	summaries := make([]record, 0, len(doc))
	for _, item := range doc {
		id, _ := item["id"].(float64)
		score, _ := item["score"].(float64)
		tag, ok := item["tag"].(string)
		if !ok {
			tag = "none"
		}
		counts[tag]++
		summaries = append(summaries, record{int64(id), int64(score), tag})
	}
	sort.SliceStable(summaries, func(a, b int) bool { return summaries[a].Score > summaries[b].Score })

	tmp, final := path+".chk.tmp", path+".chk"
	out, err := os.Create(tmp)
	must(err)
	if len(summaries) > 0 {
		top := summaries[0]
		fmt.Fprintf(out, "top=#%d(%s:%d) tags=%d\n", top.ID, top.Tag, top.Score, len(counts))
	}
	must(out.Close())
	must(os.Rename(tmp, final))
	a, err := os.OpenFile(final, os.O_APPEND|os.O_WRONLY, 0o644)
	must(err)
	_, err = a.WriteString("verified\n")
	must(err)
	must(a.Close())
	must(os.Remove(final))
	must(os.Remove(path))

	var acc uint64
	for _, s := range summaries {
		acc = acc*131 + (uint64(s.ID) ^ uint64(s.Score))
	}
	fmt.Printf("region_json count=%d acc=%x\n", len(summaries), acc)
}
