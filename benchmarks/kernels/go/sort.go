// Sorts random integers with the sort of the standard library.
package main

import (
	"fmt"
	"os"
	"slices"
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
	var values []int64
	x := uint64(88172645463325252)
	for i := size(50_000); i > 0; i-- {
		x ^= x << 13
		x ^= x >> 7
		x ^= x << 17
		values = append(values, int64(x>>1))
	}
	slices.Sort(values)
	var check uint64
	for _, value := range values {
		check = check*31 + uint64(value)
	}
	fmt.Println(check)
}
