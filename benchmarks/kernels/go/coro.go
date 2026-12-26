// Bounded worker pool: producer -> dispatcher (select) -> semaphore-limited workers -> collector.
package main

import (
	"fmt"
	"os"
	"strconv"
	"sync"
	"sync/atomic"
)

type workItem struct {
	id     int64
	rounds int64
}

type resultPair struct {
	id   int64
	hash uint64
}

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
	numTasks := size(10_000)
	const concurrency = 64

	jobsCh := make(chan workItem, 256)
	resultsCh := make(chan resultPair, 256)
	sem := make(chan struct{}, concurrency)
	var wg sync.WaitGroup
	var checksum atomic.Uint64

	runWorker := func(item workItem) {
		sem <- struct{}{}
		acc := uint64(item.id) * 0x9E3779B97F4A7C15
		for i := int64(0); i < item.rounds; i++ {
			acc = (acc ^ (acc >> 13)) * 0xBF58476D1CE4E5B9
		}
		checksum.Add(acc)
		resultsCh <- resultPair{id: item.id, hash: acc}
		<-sem
		wg.Done()
	}

	producerDone := make(chan struct{})
	go func() {
		for i := int64(0); i < numTasks; i++ {
			jobsCh <- workItem{id: i, rounds: 16}
		}
		close(jobsCh)
		close(producerDone)
	}()

	dispatchedCh := make(chan int64, 1)
	go func() {
		var dispatched int64
		for {
			select {
			case item, ok := <-jobsCh:
				if !ok {
					wg.Wait()
					close(resultsCh)
					dispatchedCh <- dispatched
					return
				}
				wg.Add(1)
				dispatched++
				go runWorker(item)
			}
		}
	}()

	var received int64
	var xorFold uint64
	for pair := range resultsCh {
		xorFold ^= pair.hash ^ uint64(pair.id)
		received++
	}

	<-producerDone
	dispatched := <-dispatchedCh
	fmt.Printf("coro dispatched=%d tasks=%d checksum=%x xor=%x\n", dispatched, received, checksum.Load(), xorFold)
}
