// 100 goroutines contending on one Mutex for short critical sections.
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
	const numTasks int64 = 100
	base := n / numTasks
	rem := n % numTasks

	var mu sync.Mutex
	var counter int64
	var wg sync.WaitGroup
	wg.Add(int(numTasks))
	for i := int64(0); i < numTasks; i++ {
		iters := base
		if i < rem {
			iters++
		}
		go func(steps int64) {
			defer wg.Done()
			for j := int64(0); j < steps; j++ {
				mu.Lock()
				counter++
				mu.Unlock()
			}
		}(iters)
	}
	wg.Wait()
	fmt.Println(counter)
}
