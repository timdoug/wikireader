"""Install benchmark files in a disposable ext4 image before booting it."""

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path, PurePosixPath

E2FSPROGS = ["", "/opt/homebrew/opt/e2fsprogs/sbin/"]


def e2fsprogs(tool):
    for prefix in E2FSPROGS:
        if shutil.which(prefix + tool):
            return prefix + tool
    sys.exit(f"guest-image: {tool} (e2fsprogs) is needed")


def debugfs_path(path):
    value = str(path)
    if any(c in value for c in '"\n\r'):
        sys.exit(f"guest-image: unsupported debugfs path {value!r}")
    return f'"{value}"'


def inode_types(disk, paths):
    # One read-only pass for the entire tree. debugfs exits successfully
    # even when a pathname lookup fails, and echoes each command on stdout.
    batch = "".join(f"stat {debugfs_path(path)}\n" for path in paths)
    stat = subprocess.run([e2fsprogs("debugfs"), "-f", "-", str(disk)],
                          input=batch, capture_output=True, text=True,
                          env=dict(os.environ, LC_ALL="C"), check=True)
    blocks = re.split(r"^debugfs: stat .*\n", stat.stdout, flags=re.M)[1:]
    if len(blocks) != len(paths):
        sys.exit(f"guest-image: couldn't inspect {disk}: {stat.stderr.strip()}")
    kinds = {}
    for path, block in zip(paths, blocks):
        match = re.search(r"^Inode: .*?Type: (\S+)", block)
        if match:
            kinds[path] = match.group(1)
        elif block.strip():
            sys.exit(f"guest-image: couldn't read inode type for {path}")
    return kinds


def install_files(disk, files, grow=0):
    """Copy a mapping of guest paths to (source, mode) pairs in one batch."""
    files = {PurePosixPath("/") / guest: (Path(host), mode)
             for guest, (host, mode) in files.items()}
    for guest, (host, _) in files.items():
        if not host.is_file():
            sys.exit(f"guest-image: missing input {host}")
        if guest == PurePosixPath("/") or ".." in guest.parts:
            sys.exit(f"guest-image: invalid target {guest}")
        debugfs_path(host)
        debugfs_path(guest)
    if grow:
        with open(disk, "r+b") as f:
            f.truncate(disk.stat().st_size + (grow << 20))
    # Replay a journal left by a guest that wasn't shut down cleanly, or
    # the guest's own replay at mount overwrites the blocks written here.
    fsck = subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if fsck.returncode not in (0, 1, 2):
        sys.exit(f"guest-image: e2fsck failed with status {fsck.returncode}")
    if grow:
        subprocess.run([e2fsprogs("resize2fs"), str(disk)], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not files:
        return
    dirs = sorted({d for g in files for d in g.parents if str(d) != "/"},
                  key=lambda d: (len(d.parts), d))
    # debugfs mkdir on an existing directory can leave an unlinked inode
    # and inconsistent allocation bitmaps (e2fsprogs 1.47.4).
    kinds = inode_types(disk, [*dirs, *files])
    commands = []
    for directory in dirs:
        if directory in files or kinds.get(directory) not in (None, "directory", "symlink"):
            sys.exit(f"guest-image: {directory} must be a directory")
        if directory not in kinds:
            commands.append(f"mkdir {debugfs_path(directory)}")
    for guest, (host, mode) in files.items():
        if kinds.get(guest) == "directory":
            sys.exit(f"guest-image: {guest} is a directory, supply the guest filename")
        target = debugfs_path(guest)
        if guest in kinds:
            commands.append(f"rm {target}")
        commands.extend((f"write {debugfs_path(host)} {target}",
                         f"set_inode_field {target} mode 0{0o100000 | mode:o}"))
    result = subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                            input="\n".join(commands) + "\n", check=True, text=True,
                            capture_output=True, env=dict(os.environ, LC_ALL="C"))
    # A write can allocate its inode and then fail, e.g. on a full disk.
    # Only the debugfs version banner belongs on stderr here.
    errors = [line for line in result.stderr.splitlines() if not line.startswith("debugfs ")]
    if errors or len(re.findall(r"^Allocated inode:", result.stdout, re.M)) != len(files):
        sys.exit(f"guest-image: couldn't install all files: {result.stderr.strip()}")
