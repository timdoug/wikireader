#!/usr/bin/env python3
"""Run the native Go smoke program on C33 Linux through Grifo."""

from pathlib import Path
import re
import subprocess
import sys


def main():
    here = Path(__file__).resolve().parent
    work = here / "work"
    root = here.parent
    result = subprocess.run(
        [sys.executable, str(root / "linux/ask-app.py"),
         "--file", f"gohello.bin={work / 'hello.bin'}", "--output", str(work / "ask"),
         "/mnt/sd/gohello.bin; echo go_rc=$?"],
        capture_output=True, text=True, timeout=600,
    )
    transcript = result.stdout.replace("\r", "")
    expected = ("go: linux/c33, 32-bit pointers", "go: goroutines, GC and file round trip passed")
    if (result.returncode != 0 or any(line not in transcript for line in expected)
            or not re.search(r"^go_rc=0$", transcript, re.MULTILINE)):
        print(transcript + result.stderr, file=sys.stderr)
        raise SystemExit("Go Linux smoke test failed")
    for line in transcript.splitlines():
        if line.startswith("go: "):
            print(line)


if __name__ == "__main__":
    main()
