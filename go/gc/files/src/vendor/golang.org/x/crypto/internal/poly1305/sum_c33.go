//go:build c33 && gc && !purego

package poly1305

import "encoding/binary"

const mask26 = (1 << 26) - 1

func unpack26(lo, hi, top uint64) (a, b, c, d, e uint32) {
	return uint32(lo) & mask26,
		uint32(lo>>26) & mask26,
		uint32(lo>>52|hi<<12) & mask26,
		uint32(hi>>14) & mask26,
		uint32(hi>>40) | uint32(top)<<24
}

func mul26(a, b uint32) uint64 { return uint64(a) * uint64(b) }

// update absorbs message blocks as five base-2²⁶ limbs, using the C33's
// 32-bit multiplier with 64-bit results. Buffering and final reduction
// continue to use the shared saturated macState representation.
func update(state *macState, msg []byte) {
	h0, h1, h2, h3, h4 := unpack26(state.h[0], state.h[1], state.h[2])
	r0, r1, r2, r3, r4 := unpack26(state.r[0], state.r[1], 0)
	r1x5, r2x5, r3x5, r4x5 := 5*r1, 5*r2, 5*r3, 5*r4

	for len(msg) > 0 {
		var block []byte
		var highBit uint32 = 1 << 24 // A full block has an extra bit at position 128.
		if len(msg) >= TagSize {
			block, msg = msg[:TagSize], msg[TagSize:]
		} else {
			var tail [TagSize]byte
			copy(tail[:], msg)
			tail[len(msg)] = 1
			block, msg, highBit = tail[:], nil, 0
		}
		m0 := binary.LittleEndian.Uint32(block[0:4])
		m1 := binary.LittleEndian.Uint32(block[4:8])
		m2 := binary.LittleEndian.Uint32(block[8:12])
		m3 := binary.LittleEndian.Uint32(block[12:16])
		h0 += m0 & mask26
		h1 += (m0>>26 | m1<<6) & mask26
		h2 += (m1>>20 | m2<<12) & mask26
		h3 += (m2>>14 | m3<<18) & mask26
		h4 += m3>>8 | highBit

		// Fold the terms above limb 4 into the low limbs with a factor
		// of five, since 2¹³⁰ ≡ 5 mod p. The message and accumulator
		// limbs are below 3·2²⁶, so all five-product sums fit in uint64.
		d0 := mul26(h0, r0) + mul26(h1, r4x5) + mul26(h2, r3x5) + mul26(h3, r2x5) + mul26(h4, r1x5)
		d1 := mul26(h0, r1) + mul26(h1, r0) + mul26(h2, r4x5) + mul26(h3, r3x5) + mul26(h4, r2x5)
		d2 := mul26(h0, r2) + mul26(h1, r1) + mul26(h2, r0) + mul26(h3, r4x5) + mul26(h4, r3x5)
		d3 := mul26(h0, r3) + mul26(h1, r2) + mul26(h2, r1) + mul26(h3, r0) + mul26(h4, r4x5)
		d4 := mul26(h0, r4) + mul26(h1, r3) + mul26(h2, r2) + mul26(h3, r1) + mul26(h4, r0)

		d1 += d0 >> 26
		d2 += d1 >> 26
		d3 += d2 >> 26
		d4 += d3 >> 26
		d0 = (d0 & mask26) + 5*(d4>>26)
		h0 = uint32(d0) & mask26
		h1 = (uint32(d1) & mask26) + uint32(d0>>26)
		h2 = uint32(d2) & mask26
		h3 = uint32(d3) & mask26
		h4 = uint32(d4) & mask26
	}

	// Normalize the low limbs before packing; retain any top carry so
	// finalize can subtract p as usual.
	h2 += h1 >> 26
	h1 &= mask26
	h3 += h2 >> 26
	h2 &= mask26
	h4 += h3 >> 26
	h3 &= mask26
	state.h[0] = uint64(h0) | uint64(h1)<<26 | uint64(h2)<<52
	state.h[1] = uint64(h2>>12) | uint64(h3)<<14 | uint64(h4)<<40
	state.h[2] = uint64(h4 >> 24)
}
