// Adds up a million integers, again and again, after changing one.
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

//go:noinline
func sum(values []int64) int64 {
	var total int64
	for _, value := range values {
		total += value
	}
	return total
}

func main() {
	var values []int64
	for i := int64(0); i < 1_000_000; i++ {
		values = append(values, i)
	}
	var total int64
	for round := int64(0); round < size(1000); round++ {
		// Otherwise the sum could be taken out of the loop, being always the same.
		values[round%1000] = round * 3
		total += sum(values) ^ round
	}
	fmt.Println(total)
}
