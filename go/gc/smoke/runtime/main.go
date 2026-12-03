package main

import (
	"runtime"
	"sync/atomic"
)

//go:noinline
func readFrame(data *[2048]byte, index int) int {
	return int(data[index])
}

func growStack(depth int) int {
	var data [2048]byte
	index := depth & (len(data) - 1)
	data[index] = byte(depth + 1)
	total := 0
	if depth > 0 {
		total = growStack(depth - 1)
	}
	return total + readFrame(&data, index)
}

func main() {
	if runtime.GOOS != "linux" || runtime.GOARCH != "c33" {
		panic("unexpected target")
	}
	println("gc runtime:", runtime.Version(), runtime.GOOS, runtime.GOARCH)
	if total := growStack(24); total != 325 {
		panic(total)
	}
	var counter int64
	if old := atomic.SwapInt64(&counter, 1<<40); old != 0 || atomic.LoadInt64(&counter) != 1<<40 {
		panic("64-bit atomic swap returned an incorrect value")
	}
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
	groups := make(map[int][]int)
	for index := range 4 {
		groups[index] = <-results
	}
	runtime.GC()
	total := 0
	for _, values := range groups {
		for _, value := range values {
			total += value
		}
	}
	if total != 20800 {
		panic(total)
	}
	println("gc runtime: stack growth, goroutines, channels, maps and GC passed")
}
