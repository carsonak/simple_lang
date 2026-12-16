// Grows a list of a million integers, again and again.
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
	total := 0
	for round := int64(0); round < size(100); round++ {
		var values []int64
		for i := int64(0); i < 1_000_000; i++ {
			values = append(values, i)
		}
		total += len(values)
	}
	fmt.Println(total)
}
