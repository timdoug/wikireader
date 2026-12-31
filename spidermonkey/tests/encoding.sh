#!/bin/sh
# Compare the encodings of the JIT assembler
# (work/src/js/src/jit/c33/Encoding-c33.h) with those of llvm-mc.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
mc=$root/host-tools/toolchain-c33/work/llvm-build/bin/llvm-mc
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

cat > "$tmp/gen.cpp" <<'EOF'
#include "Encoding-c33.h"
#include <cstdio>
#include <utility>
using namespace js::jit::c33;

template <typename... A>
static void insn(uint16_t code, const char* format, A... args) {
  printf("%04x\t", code);
  printf(format, args...);
  putchar('\n');
}
struct RR { OpRR op; const char* format; };
struct RI { OpRI op; const char* format; int imm; };

int main() {
  // The formats have the operands in the order rd, rs.
  RR rr[] = {
      {RR_LoadB, "ld.b %%r%d,[%%r%d]"},   {RR_LoadUB, "ld.ub %%r%d,[%%r%d]"},
      {RR_LoadH, "ld.h %%r%d,[%%r%d]"},   {RR_LoadUH, "ld.uh %%r%d,[%%r%d]"},
      {RR_LoadW, "ld.w %%r%d,[%%r%d]"},   {RR_LoadWInc, "ld.w %%r%d,[%%r%d]+"},
      {RR_Add, "add %%r%d,%%r%d"},        {RR_Sub, "sub %%r%d,%%r%d"},
      {RR_Cmp, "cmp %%r%d,%%r%d"},        {RR_Mov, "ld.w %%r%d,%%r%d"},
      {RR_And, "and %%r%d,%%r%d"},        {RR_Or, "or %%r%d,%%r%d"},
      {RR_Xor, "xor %%r%d,%%r%d"},        {RR_Not, "not %%r%d,%%r%d"},
      {RR_Adc, "adc %%r%d,%%r%d"},        {RR_Sbc, "sbc %%r%d,%%r%d"},
      {RR_ExtB, "ld.b %%r%d,%%r%d"},      {RR_ExtUB, "ld.ub %%r%d,%%r%d"},
      {RR_ExtH, "ld.h %%r%d,%%r%d"},      {RR_ExtUH, "ld.uh %%r%d,%%r%d"},
      {RR_Mul, "mlt.w %%r%d,%%r%d"},      {RR_MulU, "mltu.w %%r%d,%%r%d"},
      {RR_Swap, "swap %%r%d,%%r%d"},      {RR_SwapH, "swaph %%r%d,%%r%d"},
      {RR_Srl, "srl %%r%d,%%r%d"},        {RR_Sll, "sll %%r%d,%%r%d"},
      {RR_Sra, "sra %%r%d,%%r%d"},        {RR_Rr, "rr %%r%d,%%r%d"},
      {RR_Rl, "rl %%r%d,%%r%d"},          {RR_LoadLinked, "ll.w %%r%d,[%%r%d]"},
      {RR_StoreCond, "sc.w %%r%d,[%%r%d]"}, {RR_CmpS, "fcmp.s %%r%d,%%r%d"},
  };
  int pairs[][2] = {{1, 2}, {14, 0}, {7, 13}};
  for (auto& i : rr)
    for (auto& p : pairs) insn(EncodeRR(i.op, p[0], p[1]), i.format, p[0], p[1]);

  RR stores[] = {
      {RR_StoreB, "ld.b [%%r%d],%%r%d"}, {RR_StoreH, "ld.h [%%r%d],%%r%d"},
      {RR_StoreW, "ld.w [%%r%d],%%r%d"}, {RR_StoreWInc, "ld.w [%%r%d]+,%%r%d"},
  };
  for (auto& i : stores) insn(EncodeRR(i.op, 3, 14), i.format, 14, 3);

  RR dd[] = {
      {RR_AddD, "fadd.d %%r%d,%%r%d"}, {RR_SubD, "fsub.d %%r%d,%%r%d"},
      {RR_MulD, "fmul.d %%r%d,%%r%d"}, {RR_DivD, "fdiv.d %%r%d,%%r%d"},
      {RR_CmpD, "fcmp.d %%r%d,%%r%d"},
  };
  for (auto& i : dd) insn(EncodeRR(i.op, 12, 10), i.format, 12, 10);
  RR scalar[] = {
      {RR_DivRemU, "divremu.w %%r%d,%%r%d"},
      {RR_AddS, "fadd.s %%r%d,%%r%d"}, {RR_SubS, "fsub.s %%r%d,%%r%d"},
      {RR_MulS, "fmul.s %%r%d,%%r%d"}, {RR_DivS, "fdiv.s %%r%d,%%r%d"},
  };
  for (auto& i : scalar)
    for (int rd = 0; rd < 16; rd++)
      for (int rs = 0; rs < 16; rs++)
        insn(EncodeRR(i.op, rd, rs), i.format, rd, rs);
  insn(EncodeRR(RR_IntToD, 12, 5), "itof.d %%r12,%%r5");
  insn(EncodeRR(RR_UintToD, 12, 5), "utof.d %%r12,%%r5");
  insn(EncodeRR(RR_DToInt, 5, 12), "ftoi.d %%r5,%%r12");
  insn(EncodeRR(RR_DToUint, 5, 12), "ftou.d %%r5,%%r12");
  insn(EncodeRR(RR_SToD, 12, 13), "fcvt.d.s %%r12,%%r13");
  insn(EncodeRR(RR_DToS, 13, 12), "fcvt.s.d %%r13,%%r12");
  insn(EncodeRR(RR_LoadLinkedD, 12, 14), "ll.d %%r12,[%%r14]");
  insn(EncodeRR(RR_StoreCondD, 12, 14), "sc.d %%r12,[%%r14]");

  RI ri[] = {
      {RI_Add, "add %%r13,%d", 63},  {RI_Sub, "sub %%r13,%d", 40},
      {RI_Cmp, "cmp %%r13,%d", -32}, {RI_Mov, "ld.w %%r13,%d", -1},
      {RI_And, "and %%r13,%d", -16}, {RI_Or, "or %%r13,%d", 31},
      {RI_Xor, "xor %%r13,%d", -7},  {RI_Not, "not %%r13,%d", 9},
      {RI_LoadSpB, "ld.b %%r13,[%%sp+%d]", 33},
      {RI_LoadSpUB, "ld.ub %%r13,[%%sp+%d]", 33},
      {RI_LoadSpH, "ld.h %%r13,[%%sp+%d]", 33},
      {RI_LoadSpUH, "ld.uh %%r13,[%%sp+%d]", 33},
      {RI_LoadSpW, "ld.w %%r13,[%%sp+%d]", 33},
      {RI_StoreSpB, "ld.b [%%sp+%d],%%r13", 33},
      {RI_StoreSpH, "ld.h [%%sp+%d],%%r13", 33},
      {RI_StoreSpW, "ld.w [%%sp+%d],%%r13", 33},
  };
  for (auto& i : ri) insn(EncodeRI(i.op, 13, i.imm), i.format, i.imm);

  const char* shifts[] = {"srl", "sll", "sra", "rr", "rl"};
  for (int op = 0; op < 5; op++)
    for (int count : {1, 15, 16, 31})
      insn(EncodeShift(Shift(op), 13, count), "%s %%r13,%d", shifts[op], count);

  std::pair<OpBranch, const char*> branches[] = {
      {B_Gt, "jrgt"},   {B_Ge, "jrge"},   {B_Lt, "jrlt"},   {B_Le, "jrle"},
      {B_Ugt, "jrugt"}, {B_Uge, "jruge"}, {B_Ult, "jrult"}, {B_Ule, "jrule"},
      {B_Eq, "jreq"},   {B_Ne, "jrne"},   {B_Call, "call"}, {B_Jump, "jp"},
  };
  for (auto& i : branches)
    for (int disp : {2, -3})
      insn(EncodeBranch(i.first, disp), "%s %d", i.second, disp);

  insn(EncodeLoadSpecial(14, SR_PSR), "ld.w %%r14,%%psr");
  insn(EncodeLoadSpecial(14, SR_SP), "ld.w %%r14,%%sp");
  insn(EncodeLoadSpecial(14, SR_ALR), "ld.w %%r14,%%alr");
  insn(EncodeLoadSpecial(14, SR_AHR), "ld.w %%r14,%%ahr");
  insn(EncodeLoadSpecial(14, SR_TP), "ld.w %%r14,%%tp");
  insn(EncodeStoreSpecial(SR_SP, 14), "ld.w %%sp,%%r14");
  insn(EncodeAddSp(1023), "add %%sp,1023");
  insn(EncodeSubSp(5), "sub %%sp,5");
  insn(EncodePush(9), "push %%r9");
  insn(EncodePop(9), "pop %%r9");
  insn(EncodeCallReg(9), "call %%r9");
  insn(EncodeJumpReg(9), "jp %%r9");
  insn(EncodeClz(9), "clz.w %%r9");
  insn(EncodeCtz(9), "ctz.w %%r9");
  insn(EncodeIntToS(9), "itof.s %%r9");
  insn(EncodeSToInt(9), "ftoi.s %%r9");
  insn(EncodeExt(0x1abc), "ext %d", 0x1abc);
  insn(Nop, "nop");
  insn(Ret, "ret");
  insn(Fence, "fence");
  insn(Breakpoint, "int 3");
}
EOF
clang++ -std=c++20 -Wno-format-security -I"$here/../work/src/js/src/jit/c33" -o "$tmp/gen" "$tmp/gen.cpp"
"$tmp/gen" > "$tmp/all"
cut -f2 "$tmp/all" > "$tmp/a.s"
cut -f1 "$tmp/all" > "$tmp/ours"
"$mc" --triple=c33mmu-unknown-linux-musl --show-encoding "$tmp/a.s" |
	sed -n 's/.*encoding: \[\(.*\)\].*/\1/p' |
	sed 's/^0x\(..\),0x\(..\)$/\2\1/' > "$tmp/theirs"
if cmp -s "$tmp/ours" "$tmp/theirs"; then
	echo "$(wc -l < "$tmp/all" | tr -d ' ') encodings match"
else
	paste "$tmp/ours" "$tmp/theirs" "$tmp/a.s" | awk '$1 != $2'
	exit 1
fi
