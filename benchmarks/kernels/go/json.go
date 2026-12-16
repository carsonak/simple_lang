// Reads the JSON file on the command line three times.
package main

import (
	"encoding/json"
	"fmt"
	"os"
)

func main() {
	text, _ := os.ReadFile(os.Args[1])
	for i := 0; i < 3; i++ {
		var value any
		if err := json.Unmarshal(text, &value); err != nil {
			panic(err)
		}
		fmt.Println(len(value.([]any)))
	}
}
