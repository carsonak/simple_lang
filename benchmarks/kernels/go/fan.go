// Fan-out / fan-in: 1 producer, 100 workers, and 1 collector over bounded channels.
package main

import (
	"fmt"
	"os"
	"strconv"
	"sync"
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
	jobs := make(chan int64, 256)
	results := make(chan int64, 256)

	producerDone := make(chan struct{})
	go func() {
		for i := int64(0); i < n; i++ {
			jobs <- i
		}
		close(jobs)
		close(producerDone)
	}()

	var wg sync.WaitGroup
	wg.Add(100)
	for w := 0; w < 100; w++ {
		go func() {
			defer wg.Done()
			for v := range jobs {
				results <- v*2 + 1
			}
		}()
	}

	poolDone := make(chan struct{})
	go func() {
		wg.Wait()
		close(results)
		close(poolDone)
	}()

	var total int64
	for v := range results {
		total += v
	}
	<-producerDone
	<-poolDone
	fmt.Println(total)
}
