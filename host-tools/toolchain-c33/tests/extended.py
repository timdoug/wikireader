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

        unary = {"itof.s": 0x0120, "ftoi.s": 0x0130,
                 "clz.w": 0x02e0, "ctz.w": 0x02f0}
        for op, base in unary.items():
            for rd in range(16):
                lines.append(f"{op} %r{rd}")
                words.extend(struct.pack("<H", base | rd))
        register_ops = {
            "mul8x4": 0xf000, "addsat.b": 0xf100, "crc32.w": 0xf200, "divremu.w": 0xf300,
            "fadd.s": 0xf400, "fsub.s": 0xf500, "fmul.s": 0xf600, "fdiv.s": 0xf700,
        }
        for op, group in register_ops.items():
            for rs in range(16):
                for rd in range(16):
                    lines.append(f"{op} %r{rd},%r{rs}")
                    words.extend(struct.pack("<H", group | rs << 4 | rd))

        # 1 marks an operand that is a register pair, so an even number.
        fpu_ops = {
            "fadd.d": (0xe000, 1, 1), "fsub.d": (0xe100, 1, 1),
            "fmul.d": (0xe200, 1, 1), "fdiv.d": (0xe300, 1, 1),
            "fcmp.d": (0xe400, 1, 1), "fcmp.s": (0xe500, 0, 0),
            "itof.d": (0xe800, 1, 0), "utof.d": (0xe900, 1, 0),
            "ftoi.d": (0xea00, 0, 1), "ftou.d": (0xeb00, 0, 1),
            "fcvt.d.s": (0xec00, 1, 0), "fcvt.s.d": (0xed00, 0, 1),
        }
        for op, (base, rd_pair, rs_pair) in fpu_ops.items():
            for rd in range(0, 16, 1 + rd_pair):
                for rs in range(0, 16, 1 + rs_pair):
                    lines.append(f"{op} %r{rd},%r{rs}")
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
            r"f(?:add|sub|mul|div|cmp)\.[sd]|[iuf]to[fiu]\.[sd]|fcvt\.(?:d\.s|s\.d)|"
            r"c[lt]z\.w)\s+(\S+)", dump)
        if [" ".join(pair) for pair in instructions] != lines:
            raise SystemExit("Disassembly didn't recover the original operands")

        # A prefixed word belongs to SIMD, even for reserved vector opcodes.
        # The same halfword immediately afterwards must decode independently.
        pairs = [(0xc002, 0xf013, "mul8x4"), (0xc000, 0xf4c4, "fadd.s"),
                 (0xdfff, 0xf811, "fill.w")]
        result = assemble("-mc33mmu", [f".short 0x{x:04x},0x{y:04x},0x{y:04x}"
                                       for x, y, _ in pairs])
        if result.returncode:
            raise SystemExit(result.stderr)
        dump = subprocess.check_output([prefix + "objdump", "-d", obj], text=True)
        for x, y, op in pairs:
            if f"0x{x:04x},0x{y:04x}" not in dump or dump.count(op) != 1:
                raise SystemExit(f"Incorrect vector/scalar boundary for {op}")
        if args.gdb:
            def disassemble(count):
                return subprocess.check_output([prefix + "gdb", "-nx", "-batch", obj,
                                                "-ex", f"x/{count}i 0"], text=True)

            dump = disassemble(2 * len(pairs))
            if any(dump.count(op) != 1 for _, _, op in pairs):
                raise SystemExit("GDB didn't select the extended core")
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
        # Check all 352 vacated encodings as well as the reserved scalar groups.
        holes = [base | rd for base in (0x0060, 0x0160, 0x0260, 0x0360, 0x01e0,
                                        0x0380, 0x03a0, 0xbf60, 0xbfa0)
                 for rd in range(32)]
        holes += [base | rd for base in (0x03d0, 0x03f0, 0x07c0, 0x07e0)
                  for rd in range(16)]
        undefined("-mc33mmu", holes + list(range(0xfb00, 0x10000)))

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
        for op, (_, rd_pair, rs_pair) in fpu_ops.items():
            for bad, line in ((rd_pair, f"{op} %r1,%r2"), (rs_pair, f"{op} %r2,%r1")):
                if bad:
                    if assemble("-mc33mmu", [line]).returncode == 0:
                        raise SystemExit(f"Assembler accepted {line}")
                    rejected += 1
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} %r2,%r4"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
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
    print(f"All {len(lines)} encodings and {rejected} invalid operands or modes passed")


if __name__ == "__main__":
    main()
