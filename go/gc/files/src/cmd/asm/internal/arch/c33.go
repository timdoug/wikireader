// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

package arch

import (
	"cmd/internal/obj"
	"cmd/internal/obj/c33"
	"strconv"
)

func archC33() *Arch {
	registers := map[string]int16{"SP": c33.REGSP, "PSR": c33.REGPSR, "FP": RFP, "SB": RSB, "PC": RPC}
	for i := range 16 {
		registers["R"+strconv.Itoa(i)] = int16(c33.REG_R0 + i)
	}
	registers["g"] = c33.REGG
	registers["ALR"] = c33.REGALR
	registers["AHR"] = c33.REGAHR
	instructions := make(map[string]obj.As)
	for i, name := range obj.Anames {
		instructions[name] = obj.As(i)
	}
	for i, name := range c33.Anames {
		if name != "" {
			instructions[name] = obj.ABaseC33 + obj.As(i)
		}
	}
	return &Arch{
		LinkArch: &c33.Linkc33, Instructions: instructions, Register: registers,
		RegisterNumber: nilRegisterNumber,
		IsJump: func(word string) bool {
			switch instructions[word] {
			case obj.AJMP, obj.ACALL, c33.ABEQ, c33.ABNE, c33.ABLT, c33.ABLE, c33.ABLTU, c33.ABLEU:
				return true
			}
			return false
		},
	}
}
