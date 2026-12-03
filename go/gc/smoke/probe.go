package probe

//go:noinline
//go:nosplit
func mix(value, index uint32) uint32 {
	return (value + index) ^ 0xc3301234
}

//go:nosplit
func Step(value, count uint32) uint32 {
	for i := range count {
		value = mix(value, i)
	}
	return value
}

func Narrow(s int8, h uint16) (uint8, bool, int32) {
	return uint8(h), s < -1, int32(s) + int32(h)
}

var counter uint32 = 0xfedcba98

func Global(delta uint32) uint32 {
	counter += delta
	return counter
}

//go:nosplit
func Arithmetic(a, b, count uint32) uint32 {
	high := uint32(uint64(a) * uint64(b) >> 32)
	return high ^ ((a + b) >> count) ^ uint32(int32(a)>>count)
}

func CopyBlock(block [8]uint32) [8]uint32 {
	return block
}

func Divide(a, b int32) (int32, int32) {
	if b == 0 {
		return 0, 0
	}
	return a / b, a % b
}

func LoadPointer(p *uint32) uint32 {
	return *p
}
