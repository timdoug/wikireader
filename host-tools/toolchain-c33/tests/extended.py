#!/usr/bin/env python3
"""Round-trip the optional C33 MMU instructions with GNU binutils."""
import argparse
from pathlib import Path
import re
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", default="c33mmu-linux-musl-",
                        help="path and prefix of the tools, including the trailing dash")
    parser.add_argument("--gdb", action="store_true",
                        help="also check mode selection in the cross-debugger")
    args = parser.parse_args()
    prefix = args.prefix

    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / "ops.o"
        raw = Path(tmp) / "ops.bin"

        def assemble(mode, lines):
            return subprocess.run([prefix + "as", mode, "-o", obj],
                                  input="\n".join(lines) + "\n", text=True, capture_output=True)

        lines = []
        words = bytearray()
        line_ops = {"fill.w": 0xf800, "copy.w": 0xf900, "copyu.w": 0xfa00}
        for op, group in line_ops.items():
            for rb in range(16):
                for rs in range(16):
                    lines.append(f"{op} [%r{rb}]+,%r{rs}")
                    words.extend(struct.pack("<H", group | rb << 4 | rs))

        unary = {"clz.w": 0x02e0, "ctz.w": 0x02f0}
        for op, base in unary.items():
            for rd in range(16):
                lines.append(f"{op} %r{rd}")
                words.extend(struct.pack("<H", base | rd))
        register_ops = {
            "mul8x4": 0xf000, "addsat.b": 0xf100, "crc32.w": 0xf200, "divremu.w": 0xf300,
        }
        for op, group in register_ops.items():
            for rs in range(16):
                for rd in range(16):
                    lines.append(f"{op} %r{rd},%r{rs}")
                    words.extend(struct.pack("<H", group | rs << 4 | rd))

        fpu_ops = [
            ("fadd.d", 0xe000, "dd"), ("fsub.d", 0xe100, "dd"),
            ("fmul.d", 0xe200, "dd"), ("fdiv.d", 0xe300, "dd"),
            ("fcmp.d", 0xe400, "dd"), ("fcmp.s", 0xe500, "ss"),
            ("itof.s", 0xe600, "sr"), ("ftoi.s", 0xe700, "rs"),
            ("itof.d", 0xe800, "dr"), ("utof.d", 0xe900, "dr"),
            ("ftoi.d", 0xea00, "rd"), ("ftou.d", 0xeb00, "rd"),
            ("fcvt.d.s", 0xec00, "ds"), ("fcvt.s.d", 0xed00, "sd"),
            ("fadd.s", 0xf400, "ss"), ("fsub.s", 0xf500, "ss"),
            ("fmul.s", 0xf600, "ss"), ("fdiv.s", 0xf700, "ss"),
            ("fmov.s", 0xfb00, "sr"), ("fmov.s", 0xfc00, "rs"),
            ("fmov.s", 0xfd00, "ss"), ("fmov.d", 0xfe00, "dd"),
        ]
        for op, base, (dst, src) in fpu_ops:
            for rd in range(16):
                for rs in range(16):
                    lines.append(f"{op} %{dst}{rd},%{src}{rs}")
                    words.extend(struct.pack("<H", base | rs << 4 | rd))

        result = assemble("-mc33mmu", lines)
        if result.returncode:
            raise SystemExit(result.stderr)
        subprocess.run([prefix + "objcopy", "-O", "binary", "-j", ".text", obj, raw],
                       check=True)
        if raw.read_bytes() != words:
            raise SystemExit("Unexpected C33 MMU instruction encoding")
        dump = subprocess.check_output([prefix + "objdump", "-d", obj], text=True)
        instructions = re.findall(
            r"\b(fill\.w|copyu?\.w|crc32\.w|divremu\.w|mul8x4|addsat\.b|"
            r"f(?:add|sub|mul|div|cmp|mov)\.[sd]|[iuf]to[fiu]\.[sd]|fcvt\.(?:d\.s|s\.d)|"
            r"c[lt]z\.w)\s+(\S+)", dump)
        if [" ".join(pair) for pair in instructions] != lines:
            raise SystemExit("Disassembly didn't recover the original operands")

        # A prefixed word belongs to SIMD, even for reserved vector opcodes.
        # The same halfword immediately afterwards must decode independently.
        pairs = [(0xc002, 0xf013, "mul8x4"), (0xc000, 0xf4c4, "fadd.s"),
                 (0xc070, 0xf311, "divremu.w")]
        result = assemble("-mc33mmu", [f".short 0x{x:04x},0x{y:04x},0x{y:04x}"
                                       for x, y, _ in pairs])
        if result.returncode:
            raise SystemExit(result.stderr)
        dump = subprocess.check_output([prefix + "objdump", "-d", obj], text=True)
        for x, y, op in pairs:
            vector = "vadd.b %v3,%v1,%v2" if x == 0xc002 else f"0x{x:04x},0x{y:04x}"
            if vector not in " ".join(dump.split()) or dump.count(op) != 1:
                raise SystemExit(f"Incorrect vector/scalar boundary for {op}")
        if args.gdb:
            def disassemble(count):
                return subprocess.check_output([prefix + "gdb", "-nx", "-batch", obj,
                                                "-ex", f"x/{count}i 0"], text=True)

            dump = disassemble(2 * len(pairs))
            decoded = " ".join(dump.split())
            if (any(dump.count(op) != 1 for _, _, op in pairs) or
                    "vadd.b %v3,%v1,%v2" not in decoded or
                    "fadd.s %s4,%s12" not in decoded):
                raise SystemExit("GDB didn't decode the C33ext register banks")
            result = assemble("-mc33pe", [".short 0xf4c4"])
            if result.returncode or ".short" not in disassemble(1):
                raise SystemExit("GDB didn't select the PE core")

        # Every mnemonic in the table of the assembler is covered above.
        table = Path(__file__).parent.parent / "binutils/files/opcodes/c33-opc.c"
        table = table.read_text(encoding="latin-1").split("c33_mmu_opcodes[] =")[1]
        names = set(re.findall(r'^\{ "([^"]+)"', table.split("{ 0, 0, 0")[0], re.M))
        elsewhere = {"ll.w", "sc.w", "ll.d", "sc.d", "fence", "tlbi.va", "tlbi.asid", "tlbi.all"}
        untested = names - {line.split()[0] for line in lines} - elsewhere
        if untested:
            raise SystemExit(f"Untested mnemonics: {sorted(untested)}")

        # Decode as PE explicitly. Raw binary mode can select the Advanced
        # core, which has different instructions in the same address space.
        def undefined(mode, values):
            result = assemble(mode, [f".short 0x{w:04x}" for w in values])
            if result.returncode:
                raise SystemExit(result.stderr)
            dump = subprocess.check_output([prefix + "objdump", "-d", obj], text=True)
            unknown = [int(w, 16) for w in re.findall(r"\.short\s+0x([0-9a-f]+)", dump)]
            if unknown != values:
                raise SystemExit(f"{mode} decoded a reserved instruction")

        undefined("-mc33pe", [w for w, in struct.iter_unpack("<H", words)])
        # Vacated encodings and the reserved scalar group.
        holes = [base | rd for base in (0x0060, 0x0120, 0x0160, 0x0260, 0x0360, 0x01e0,
                                        0x0380, 0x03a0, 0xbf60, 0xbfa0)
                 for rd in range(32)]
        holes += [base | rd for base in (0x03d0, 0x03f0, 0x07c0, 0x07e0)
                  for rd in range(16)]
        undefined("-mc33mmu", holes + list(range(0xff00, 0x10000)))

        rejected = 0
        for op in unary:
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} %r1"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
            for line in (f"{op} %r1,%r7", f"{op} 1"):
                if assemble("-mc33mmu", [line]).returncode == 0:
                    raise SystemExit(f"Assembler accepted {line}")
                rejected += 1
        for op in register_ops:
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} %r2,%r3"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
        for op, _, (dst, src) in fpu_ops:
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} %{dst}2,%{src}4"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
        for line in ("fadd.s %r1,%r2", "fmul.d %r2,%r4", "fcvt.s.d %d1,%s1",
                     "itof.s %r4", "ftoi.s %r4", "fmov.s %r1,%r2", "fmov.d %s1,%d1",
                     "fadd.s %s16,%s0", "fadd.d %d0,%dp", "ll.d %r1,[%r2]",
                     "sc.d %r1,[%r2]", "vld.d %v0,[%sp+4096]", "vld.w %v0,[%r1+-2049]",
                     "vld.q %v0,[%r1+missing]", "vins.w %v1,2*2,%r0",
                     "vld.q %v16,[%sp]", "vins.w %v1,4,%r0", "vget.w %r0,%v3,-1",
                     "vadd.b %v1,%r2,%v0", "vitof.s %v3,%v4,%v0",
                     "vdupl.w %v1,%v0,4", "valign %v0,%v1,%v2,16",
                     "vsll.w %v1,%v0,32", "vsrl.h %v1,%v0,16", "vmsk.b %v1,%r0"):
            if assemble("-mc33mmu", [line]).returncode == 0:
                raise SystemExit(f"Assembler accepted {line}")
            rejected += 1
        for mode in ("-mc33pe", "-mc33adv"):
            if assemble(mode, ["vadd.b %v0,%v1,%v2"]).returncode == 0:
                raise SystemExit(f"{mode} accepted a SIMD instruction")
            rejected += 1
        vectors = [
            ("vxor %v15,%v1,%v11", 0xc26b, 0xf01f),
            ("vceq.b %v1,%v1,%v0", 0xc0c0, 0xf011),
            ("vmin.b %v1,%v1,%v3", 0xc103, 0xf011),
            ("vfadd.s %v3,%v2,%v1", 0xc401, 0xf023),
            ("vitof.s %v1,%v2", 0xc4c0, 0xf021),
            ("vtbl %v1,%v2,%v3,%v4", 0xc143, 0xf121),
            ("valign %v4,%v3,%v2,15", 0xc2f2, 0xf134),
            ("vsll.h %v2,%v3,15", 0xc00f, 0xf232),
            ("vsra.w %v5,%v6,31", 0xc0bf, 0xf265),
            ("vdup.b %v3,%r7", 0xc000, 0xf373),
            ("vdupl.w %v0,%v9,3", 0xc033, 0xf390),
            ("vmsk.b %r2,%v13", 0xc060, 0xf3d2),
            ("vins.w %v15,1,%r0", 0xc041, 0xf30f),
            ("vget.w %r5,%v3,3", 0xc053, 0xf335),
            ("vld.d %v15,[%sp+-4096]", 0xd000, 0xfb1f),
            ("vld.w %v12,[%sp+4095]", 0xcfff, 0xfb2c),
            ("vst.d [%sp],%v3", 0xc000, 0xff13),
            ("vst.w [%sp+4],%v7", 0xc004, 0xff27),
            ("vld.q %v4,[%r5]+16", 0xd010, 0xf854),
            ("vst.d [%r7+-2048],%v8", 0xc800, 0xfd78),
            ("vld.w %v11,[%r8+2047]", 0xc7ff, 0xfa8b),
        ]
        # Stack layout constants and lane numbers in preprocessed assembly.
        result = assemble("-mc33mmu", [".equ JB_V8,6",
                                       "vst.q [%r6+JB_V8*4],%v8",
                                       "vget.w %r5,%v3,(1+2)"])
        if result.returncode:
            raise SystemExit(result.stderr)
        subprocess.run([prefix + "objcopy", "-O", "binary", "-j", ".text", obj, raw],
                       check=True)
        if raw.read_bytes() != struct.pack("<4H", 0xc018, 0xfc68, 0xc053, 0xf335):
            raise SystemExit("Incorrect SIMD constant expression")

        result = assemble("-mc33mmu", [line for line, _, _ in vectors])
        if result.returncode:
            raise SystemExit(result.stderr)
        subprocess.run([prefix + "objcopy", "-O", "binary", "-j", ".text", obj, raw],
                       check=True)
        if raw.read_bytes() != b"".join(struct.pack("<HH", p, h) for _, p, h in vectors):
            raise SystemExit("Unexpected SIMD encoding")
        dump = subprocess.check_output([prefix + "objdump", "-d", obj], text=True)
        for line, _, _ in vectors:
            if line not in " ".join(dump.split()):
                raise SystemExit(f"Failed to disassemble {line}")
        for op in line_ops:
            invalid = [f"{op} [%r0],%r1", f"{op} %r0,%r1", f"{op} [%r1]+,1"]
            for line in invalid:
                if assemble("-mc33mmu", [line]).returncode == 0:
                    raise SystemExit(f"Assembler accepted {line}")
                rejected += 1
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} [%r0]+,%r3"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
    print(f"All {len(lines) + len(vectors)} encodings and {rejected} invalid operands or modes passed")


if __name__ == "__main__":
    main()
