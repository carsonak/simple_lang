// Sends integers from one task to another through a channel of 256.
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
	n := size(3_000_000)
	channel := make(chan int64, 256)
	go func() {
		for i := int64(0); i < n; i++ {
			channel <- i
		}
	}()
	var total int64
	for i := int64(0); i < n; i++ {
		total += <-channel
	}
	fmt.Println(total)
}
