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
    prefix = parser.parse_args().prefix

    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / "align.o"
        raw = Path(tmp) / "align.bin"

        def assemble(mode, lines):
            return subprocess.run([prefix + "as", mode, "-o", obj],
                                  input="\n".join(lines) + "\n", text=True, capture_output=True)

        lines = []
        words = bytearray()
        for n, base in enumerate((0x0400, 0x0600, 0x0700), 1):
            for rd in range(16):
                for rs in range(1, 16, 2):
                    lines.append(f"align{n} %r{rd},%r{rs}")
                    words.extend(struct.pack("<H", base | rs << 4 | rd))
        line_ops = {
            "fill.w": (0xbf00, (6, 7)), "copy.w": (0xbf00, (10, 11)),
            "copyu.w": (0x0300, (10, 11)), "copy565.w": (0x0200, (10, 11)),
        }
        for op, (group, bases) in line_ops.items():
            for rb in bases:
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
            "divremu.w": (0x0700, (12, 14)), "blend565": (0x0300, (8, 9)),
            "addsat.b": (0x0300, (13, 15)), "fadd.s": (0x0000, (6, 7)),
            "fsub.s": (0x0100, (6, 7)), "fmul.s": (0x0200, (6, 7)),
            "fdiv.s": (0x0300, (6, 7)), "pack565": (0x0100, (10, 11)),
            "crc32.w": (0x0100, (14, 15)),
        }
        for op, (group, sources) in register_ops.items():
            for rs in sources:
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
            r"\b(align[123]|fill\.w|copy(?:u|565)?\.w|crc32\.w|divremu\.w|blend565|pack565|addsat\.b|"
            r"f(?:add|sub|mul|div|cmp)\.[sd]|[iuf]to[fiu]\.[sd]|fcvt\.(?:d\.s|s\.d)|"
            r"c[lt]z\.w)\s+(\S+)", dump)
        if [" ".join(pair) for pair in instructions] != lines:
            raise SystemExit("Disassembly didn't recover the original operands")

        # A bare binary lacks the MMU ELF flag. Check the ordinary
        # disassembler too, to catch collisions with existing opcodes.
        plain = subprocess.check_output(
            [prefix + "objdump", "-D", "-b", "binary", "-m", "c33", raw], text=True)
        unknown = [int(s, 16) for s in re.findall(r"\.short\s+0x([0-9a-f]+)", plain)]
        # The 0xe000 group holds the %dp-relative loads of the Advanced core,
        # which the PE core and the extended core lack.
        unknown = [w for w in unknown if w >> 13 != 7]
        if unknown != [w for w, in struct.iter_unpack("<H", words) if w >> 13 != 7]:
            raise SystemExit("An extension overlaps an ordinary C33 instruction")

        rejected = 0
        for n in (1, 2, 3):
            for rs in range(0, 16, 2):
                line = f"align{n} %r1,%r{rs}"
                if assemble("-mc33mmu", [line]).returncode == 0:
                    raise SystemExit(f"Assembler accepted {line}")
                rejected += 1
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"align{n} %r2,%r1"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted align{n}")
                rejected += 1
        for op in unary:
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} %r1"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
            for line in (f"{op} %r1,%r7", f"{op} 1"):
                if assemble("-mc33mmu", [line]).returncode == 0:
                    raise SystemExit(f"Assembler accepted {line}")
                rejected += 1
        for op, (_, sources) in register_ops.items():
            for rs in range(16):
                if rs not in sources:
                    line = f"{op} %r1,%r{rs}"
                    if assemble("-mc33mmu", [line]).returncode == 0:
                        raise SystemExit(f"Assembler accepted {line}")
                    rejected += 1
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} %r2,%r{sources[0]}"]).returncode == 0:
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
        for op, (_, bases) in line_ops.items():
            invalid = [f"{op} [%r{rb}]+,%r1" for rb in range(16) if rb not in bases]
            invalid += [f"{op} [%r{bases[0]}],%r1", f"{op} %r{bases[0]},%r1",
                        f"{op} [%r{bases[1]}]+,1"]
            for line in invalid:
                if assemble("-mc33mmu", [line]).returncode == 0:
                    raise SystemExit(f"Assembler accepted {line}")
                rejected += 1
            for mode in ("-mc33pe", "-mc33adv"):
                if assemble(mode, [f"{op} [%r{bases[0]}]+,%r3"]).returncode == 0:
                    raise SystemExit(f"{mode} accepted {op}")
                rejected += 1
    print(f"All {len(lines)} encodings and {rejected} invalid operands or modes passed")


if __name__ == "__main__":
    main()
