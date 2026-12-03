// This workload runs on the C33 Linux root filesystem.
package main

import (
	"bufio"
	"crypto/sha256"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"reflect"
	"runtime"
	"syscall"
	"time"
)

func check(err error) {
	if err != nil {
		panic(err)
	}
}

type payload [8192]byte

type value int

func (v value) Add(n int) int { return int(v) + n }

func checkReflect() {
	var narrow any = int8(-123)
	if got, ok := reflect.TypeAssert[int8](reflect.ValueOf(&narrow).Elem()); !ok || got != -123 {
		panic("reflect.TypeAssert returned an incorrect int8")
	}
	change := reflect.ValueOf(func(p payload) payload {
		p[len(p)-1]++
		return p
	})
	var data payload
	data[len(data)-1] = 6
	got := change.Call([]reflect.Value{reflect.ValueOf(data)})[0].Interface().(payload)
	if got[len(got)-1] != 7 {
		panic("reflect.Call returned incorrect data")
	}

	signature := reflect.TypeFor[func(int) int]()
	double := reflect.MakeFunc(signature, func(args []reflect.Value) []reflect.Value {
		return []reflect.Value{reflect.ValueOf(int(args[0].Int()) * 2)}
	}).Interface().(func(int) int)
	add := reflect.ValueOf(value(3)).MethodByName("Add").Interface().(func(int) int)
	if got := add(double(2)); got != 7 {
		panic(fmt.Sprintf("reflected function returned %d", got))
	}
}

var nilPointer *int

func checkNilPanic() {
	defer func() {
		if _, ok := recover().(runtime.Error); !ok {
			panic("nil dereference did not raise a Go panic")
		}
	}()
	fmt.Println(*nilPointer)
}

func checkFile() {
	file, err := os.CreateTemp("", "gc-stdlib-")
	check(err)
	defer os.Remove(file.Name())
	defer file.Close()

	var fs syscall.Statfs_t
	check(syscall.Fstatfs(int(file.Fd()), &fs))
	if fs.Bsize == 0 {
		panic("fstatfs returned a zero block size")
	}

	stamp := time.Unix(1700000000, 123456789)
	check(os.Chtimes(file.Name(), stamp, stamp))
	info, err := file.Stat()
	check(err)
	if !info.ModTime().Equal(stamp) {
		panic(fmt.Sprintf("file timestamp is %v, want %v", info.ModTime(), stamp))
	}

	var usage syscall.Rusage
	check(syscall.Getrusage(syscall.RUSAGE_SELF, &usage))
}

func checkProcess() {
	out, err := exec.Command("/bin/sh", "-c", "printf c33-child").CombinedOutput()
	check(err)
	if string(out) != "c33-child" {
		panic(fmt.Sprintf("child returned %q", out))
	}
}

func checkNetwork() {
	dir, err := os.MkdirTemp("", "gc-socket-")
	check(err)
	defer os.RemoveAll(dir)
	listener, err := net.Listen("unix", filepath.Join(dir, "listener"))
	check(err)
	defer listener.Close()
	mux := http.NewServeMux()
	mux.HandleFunc("GET /probe", func(w http.ResponseWriter, _ *http.Request) {
		io.WriteString(w, "c33-unix-socket")
	})
	// A single handler and connection keep the smoke binary small.
	served := make(chan error, 1)
	go func() {
		peer, err := listener.Accept()
		if err != nil {
			served <- err
			return
		}
		defer peer.Close()
		request, err := http.ReadRequest(bufio.NewReader(peer))
		if err != nil {
			served <- err
			return
		}
		record := httptest.NewRecorder()
		mux.ServeHTTP(record, request)
		served <- record.Result().Write(peer)
	}()

	conn, err := net.DialTimeout("unix", listener.Addr().String(), 5*time.Second)
	check(err)
	defer conn.Close()
	check(conn.SetDeadline(time.Now().Add(5 * time.Second)))
	_, err = io.WriteString(conn, "GET /probe HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
	check(err)
	response, err := http.ReadResponse(bufio.NewReader(conn), nil)
	check(err)
	defer response.Body.Close()
	data, err := io.ReadAll(response.Body)
	check(err)
	check(<-served)
	if response.StatusCode != http.StatusOK || string(data) != "c33-unix-socket" {
		panic(fmt.Sprintf("HTTP returned %s with %q", response.Status, data))
	}
}

func main() {
	fmt.Printf("gc stdlib: %s on %s/%s\n", runtime.Version(), runtime.GOOS, runtime.GOARCH)
	sum := sha256.Sum256([]byte("abc"))
	if got := fmt.Sprintf("%x", sum); got != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" {
		panic(fmt.Sprintf("SHA-256 returned %s", got))
	}
	checkReflect()
	fmt.Println("gc stdlib: reflection passed")
	checkNilPanic()
	checkFile()
	fmt.Println("gc stdlib: recover and file metadata passed")
	checkProcess()
	fmt.Println("gc stdlib: subprocess passed")
	checkNetwork()
	fmt.Println("gc stdlib: HTTP over a Unix socket passed")
}
