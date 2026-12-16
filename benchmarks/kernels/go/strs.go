// Makes short texts with two numbers in them.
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
	n := size(5_000_000)
	total := 0
	for i := int64(0); i < n; i++ {
		total += len(fmt.Sprintf("item-%d-%d", i, i*3))
	}
	fmt.Println(total)
}
