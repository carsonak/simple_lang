// Starts tasks one after the other and waits for the result of each.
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
	n := size(500_000)
	var total int64
	for i := int64(0); i < n; i++ {
		result := make(chan int64, 1)
		go func() { result <- i * 2 }()
		total += <-result
	}
	fmt.Println(total)
}
