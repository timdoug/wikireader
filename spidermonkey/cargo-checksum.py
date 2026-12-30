#!/usr/bin/env python3
"""Update .cargo-checksum.json of vendored crates after patching them.

  cargo-checksum.py CRATE_DIR...

Cargo compares each file of a vendored crate with this list.
"""
import hashlib
import json
import sys
from pathlib import Path

for crate in map(Path, sys.argv[1:]):
    path = crate / ".cargo-checksum.json"
    data = json.loads(path.read_text())
    data["files"] = {
        str(f.relative_to(crate)): hashlib.sha256(f.read_bytes()).hexdigest()
        for f in sorted(crate.rglob("*"))
        if f.is_file() and f != path and f.suffix not in (".orig", ".rej")
    }
    path.write_text(json.dumps(data, separators=(",", ":")))
