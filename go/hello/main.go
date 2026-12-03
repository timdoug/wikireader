package main

import (
	"fmt"
	"os"
	"runtime"
	"time"
	"unsafe"
)

func check(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func main() {
	fmt.Printf("go: %s/%s, %d-bit pointers\n", runtime.GOOS, runtime.GOARCH, 8*unsafe.Sizeof(uintptr(0)))
	start := time.Now()
	results := make(chan []int, 4)
	for worker := 1; worker <= 4; worker++ {
		go func(worker int) {
			values := make([]int, 64)
			for index := range values {
				values[index] = worker * (index + 1)
			}
			results <- values
		}(worker)
	}
	var groups [][]int
	for worker := 0; worker < 4; worker++ {
		groups = append(groups, <-results)
	}
	runtime.GC()
	total := 0
	for _, group := range groups {
		for _, value := range group {
			total += value
		}
	}
	if total != 20800 {
		check(fmt.Errorf("goroutines returned %d, want 20800", total))
	}
	file, err := os.CreateTemp("", "wr-go-")
	check(err)
	defer os.Remove(file.Name())
	_, err = fmt.Fprintln(file, total)
	check(err)
	check(file.Close())
	data, err := os.ReadFile(file.Name())
	check(err)
	if string(data) != "20800\n" {
		check(fmt.Errorf("file round trip returned %q", data))
	}
	fmt.Printf("go: goroutines, GC and file round trip passed in %s\n", time.Since(start))
}
