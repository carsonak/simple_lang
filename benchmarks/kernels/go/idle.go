// Many goroutines parked simultaneously waiting for one channel to close; measures peak RSS.
package main

import (
	"fmt"
	"os"
	"runtime"
	"strconv"
	"sync"
	"sync/atomic"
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
	gate := make(chan struct{})
	var started atomic.Int64
	var wg sync.WaitGroup
	wg.Add(int(n))
	for i := int64(0); i < n; i++ {
		go func() {
			started.Add(1)
			<-gate
			wg.Done()
		}()
	}
	for started.Load() < n {
		runtime.Gosched()
	}
	runtime.Gosched()
	close(gate)
	wg.Wait()
	fmt.Println("ok")
}
