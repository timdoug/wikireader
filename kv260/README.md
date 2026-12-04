# C33 on the AMD Kria KV260

A C33 system for the KV260 starter kit: the C33 soft core in the fabric, its
memory in the board's DDR4, and disk, network and input served by the ARM
side as virtio-mmio devices. The C33 runs the same Linux source as the
WikiReader, with `linux/kv260.config` on top of `wikireader_defconfig`, and
the board is described by `arch/c33/boot/dts/kv260.dts`.

## Machine

The fabric holds copies of the S1C33E07 blocks used by the kernel, at their
S1C33E07 addresses: A0 RAM with the internal video RAM in area 0, the interrupt
controller, the 16-bit timers with timer 0's output wired to timer 5's
external clock, the watchdog, the clock management unit and serial
channel 0.

| Address | Device | Interrupt |
| --- | --- | --- |
| `0x00400000` | virtio-mmio block | port input 0, vector 16 |
| `0x00401000` | virtio-mmio network | port input 1, vector 17 |
| `0x00402000` | virtio-mmio keyboard | port input 2, vector 18 |
| `0x00403000` | virtio-mmio mouse | key input 1, vector 21 |
| `0x00410000` | power register: `0x5555` off, `0x7777` restart | |
| `0x10000000` | DDR4, 2 GiB | |
| `0x8fc00000` | device tree, placed by the loader | |
| `0x8fe00000` | framebuffer, 1024x768 r5g6b5 | |

The loader places the kernel's segments at their physical addresses and the
device tree at `0x8fc00000`, then starts the core at the entry point with
`0xd00dfeed` in `%r6` and the tree's address in `%r7`
(`linux/overlay/Documentation/arch/c33/booting.rst`). The initramfs mounts
the `root=` device from the tree's command line, `/dev/vda`.

## Code

- `virtio/`: the virtio-mmio transport, split virtqueues, and the block,
  network and input devices. Guest memory is reached through a translation
  callback, so the emulator and the ARM-side daemon run the same code.
- `../emulator/src/kv260.c`: `wremu-kv260`, the machine in the emulator,
  with libslirp for the network (`make -C emulator wremu-kv260`).
- `tools/nettest.c`: brings `eth0` up on slirp's network and fetches a page
  over HTTP, for images without network tools.
- `tools/net-test.py`: boots `wremu-kv260` with slirp and checks that a page
  served on the host arrives in the guest.

## Build and test

```sh
# In the build VM: the kernel and kv260.dtb into linux/artifacts/kv260.
WR_ARTIFACTS=$PWD/linux/artifacts/kv260 \
WR_LINUX_CONFIG_FRAGMENT=$PWD/linux/kv260.config ./linux/build.sh

# On the host.
make -C emulator wremu-kv260
emulator/wremu-kv260 -N -k linux/artifacts/kv260/vmlinux \
	-d linux/artifacts/kv260/kv260.dtb -b root.img
kv260/tools/net-test.py --disk root.img
```

`root.img` is an ext4 system image such as `linux.img`, with
`/usr/bin/nettest` installed for the network test. The emulator writes to
it. On the console, Ctrl-] ends the run.

The framebuffer has a node in the tree but has yet to get a driver:
simpledrm depends on an MMU.
