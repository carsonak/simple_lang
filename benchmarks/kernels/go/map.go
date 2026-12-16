// Fills a hash map with integers and looks each of them up.
package main

import (
	"fmt"
	"os"
	"strconv"
)

func size(usual int64) int64 {
	if len(os.Args) < 2 {
		return usual
	}
	n, _ := strconv.ParseInt(os.Args[1], 10, 64)
	return n
}

func main() {
	n := size(2_000_000)
	m := map[int64]int64{}
	for i := int64(0); i < n; i++ {
		m[i*7919] = i
	}
	var total int64
	for i := int64(0); i < n; i++ {
		total += m[i*7919]
	}
	fmt.Println(total)
}
