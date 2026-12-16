// Integer arithmetic in a loop, each step of which needs the one before.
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

func mix(rounds int64) uint64 {
	acc := uint64(88172645463325252)
	for i := int64(0); i < rounds; i++ {
		acc = (acc^(acc>>13))*0xBF58476D1CE4E5B9 + uint64(i)
	}
	return acc
}

func main() { fmt.Println(mix(size(500_000_000))) }
