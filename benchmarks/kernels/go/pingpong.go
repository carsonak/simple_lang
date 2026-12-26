// Two goroutines exchanging integers back and forth over two unbuffered channels.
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
	n, err := strconv.ParseInt(os.Args[1], 10, 64)
	if err != nil {
		return usual
	}
	return n
}

func main() {
	n := size(1_000_000)
	ping := make(chan int64)
	pong := make(chan int64)
	done := make(chan struct{})
	go func() {
		for i := int64(0); i < n; i++ {
			v := <-ping
			pong <- v + 1
		}
		close(done)
	}()
	var total int64
	for i := int64(0); i < n; i++ {
		ping <- i
		total += <-pong
	}
	<-done
	fmt.Println(total)
}
