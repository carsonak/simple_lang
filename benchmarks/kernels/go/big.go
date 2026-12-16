// Adds numbers that get long: the Fibonacci numbers.
package main

import (
	"fmt"
	"math/big"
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
	n := size(100_000)
	a, b := big.NewInt(0), big.NewInt(1)
	for i := int64(0); i < n; i++ {
		a.Add(a, b)
		a, b = b, a
	}
	fmt.Println(new(big.Int).Mod(b, big.NewInt(1_000_000_007)))
}
