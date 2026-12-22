/*
 * The C33 Linux machine's loader: the kernel's PT_LOAD segments at their
 * physical addresses, and the device tree with the memory node set to the
 * guest RAM and the framebuffer at the top of it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c33linux.h"

static uint8_t *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf = NULL;
	size_t cap = 0, n = 0, got;

	if (!f)
		return NULL;
	do {
		if (n == cap) {
			uint8_t *more = realloc(buf, cap = cap ? 2 * cap : 1 << 20);

			if (!more) {
				free(buf);
				fclose(f);
				return NULL;
			}
			buf = more;
		}
		got = fread(buf + n, 1, cap - n, f);
		n += got;
	} while (got);
	fclose(f);
	*len = n;
	return buf;
}

static uint32_t get32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static bool in_ram(uint64_t addr, uint64_t len, uint64_t ram_size)
{
	return addr >= C33_GUEST_BASE && addr - C33_GUEST_BASE <= ram_size &&
	       len <= ram_size - (addr - C33_GUEST_BASE);
}

static bool load_elf(struct c33_image *image, const uint8_t *d, size_t len,
		     uint64_t ram_size, char *err, size_t errlen)
{
	if (len < 52 || memcmp(d, "\177ELF\1\1", 6)) {
		snprintf(err, errlen, "not an ELF32 little-endian image");
		return false;
	}
	image->entry = get32(d + 24);
	uint32_t phoff = get32(d + 28);
	unsigned phentsize = d[42] | d[43] << 8, phnum = d[44] | d[45] << 8;

	for (unsigned i = 0; i < phnum; i++) {
		size_t ph = phoff + (size_t)i * phentsize;

		if (ph + 32 > len) {
			snprintf(err, errlen, "program header %u is past the end", i);
			return false;
		}
		uint32_t offset = get32(d + ph + 4), paddr = get32(d + ph + 12);
		uint32_t filesz = get32(d + ph + 16), memsz = get32(d + ph + 20);

		if (get32(d + ph) != 1 || memsz == 0)
			continue;
		if (filesz > memsz || (size_t)offset + filesz > len) {
			snprintf(err, errlen, "segment %u is malformed", i);
			return false;
		}
		if (!in_ram(paddr, memsz, ram_size)) {
			snprintf(err, errlen, "segment %u at %#x is outside %llu MiB of guest RAM",
				 i, paddr, (unsigned long long)(ram_size >> 20));
			return false;
		}
		if (image->nsegments == C33_SEGMENTS_MAX) {
			snprintf(err, errlen, "more than %d segments", C33_SEGMENTS_MAX);
			return false;
		}
		struct c33_segment *s = &image->segments[image->nsegments++];

		s->paddr = paddr;
		s->memsz = memsz;
		s->bytes = calloc(1, memsz);
		if (!s->bytes) {
			snprintf(err, errlen, "out of memory");
			return false;
		}
		memcpy(s->bytes, d + offset, filesz);
	}
	if (!image->nsegments) {
		snprintf(err, errlen, "no PT_LOAD segments");
		return false;
	}
	return true;
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

/*
 * Sets the size cell of the reg property of the root's memory node, the
 * first child named memory or memory@..., and the address cell of the reg
 * property of every node named framebuffer@... below the root or below
 * /reserved-memory. Each reg property has one address and one size cell.
 * Returns false if the tree is malformed or the memory node is missing.
 */
static bool patch_tree(uint8_t *fdt, size_t len, uint32_t ram_size, uint32_t framebuffer)
{
	if (len < 40 || be32(fdt) != 0xd00dfeed || be32(fdt + 4) > len)
		return false;
	uint32_t off = be32(fdt + 8), strings = be32(fdt + 12);
	int depth = 0, memory_depth = -1, reserved_depth = -1;
	bool memory_set = false, in_framebuffer[8] = { false };

	while (off + 4 <= len) {
		uint32_t token = be32(fdt + off);

		off += 4;
		if (token == 1) {		/* FDT_BEGIN_NODE */
			const char *name = (const char *)fdt + off;
			size_t n = strnlen(name, len - off);

			if (++depth >= (int)(sizeof in_framebuffer / sizeof in_framebuffer[0]))
				return false;
			if (depth == 2 && memory_depth < 0 &&
			    (!strcmp(name, "memory") || !strncmp(name, "memory@", 7)))
				memory_depth = depth;
			if (depth == 2 && !strcmp(name, "reserved-memory"))
				reserved_depth = depth;
			in_framebuffer[depth] = !strncmp(name, "framebuffer@", 12) &&
				(depth == 2 || (depth == 3 && reserved_depth == 2));
			off += (uint32_t)(n + 4) & ~3u;
		} else if (token == 2) {	/* FDT_END_NODE */
			if (depth == memory_depth)
				memory_depth = -2;
			if (depth == reserved_depth)
				reserved_depth = -1;
			if (depth-- == 0)
				return false;
		} else if (token == 3) {	/* FDT_PROP */
			if (off + 8 > len)
				return false;
			uint32_t plen = be32(fdt + off), nameoff = be32(fdt + off + 4);

			off += 8;
			if (off + plen > len || strings + nameoff >= len)
				return false;
			bool reg = plen == 8 && !strcmp((const char *)fdt + strings + nameoff, "reg");

			if (reg && depth == memory_depth) {
				put_be32(fdt + off + 4, ram_size);
				memory_set = true;
			}
			if (reg && in_framebuffer[depth])
				put_be32(fdt + off, framebuffer);
			off += (plen + 3) & ~3u;
		} else if (token == 9) {	/* FDT_END */
			break;
		} else if (token != 4) {	/* FDT_NOP */
			return false;
		}
	}
	return memory_set;
}

bool c33_image_load(struct c33_image *image, const char *kernel, const char *tree,
		    uint64_t ram_size, char *err, size_t errlen)
{
	size_t len;
	uint8_t *d;
	bool ok;

	memset(image, 0, sizeof *image);
	if (ram_size < (16u << 20) || ram_size > (2ull << 30) || (ram_size & 0xfffff)) {
		snprintf(err, errlen, "guest RAM of %llu bytes is not 16 MiB-2 GiB in whole MiB",
			 (unsigned long long)ram_size);
		return false;
	}
	d = read_file(kernel, &len);
	if (!d) {
		snprintf(err, errlen, "cannot read %s", kernel);
		return false;
	}
	ok = load_elf(image, d, len, ram_size, err, errlen);
	free(d);
	if (!ok)
		return false;

	image->tree = read_file(tree, &image->tree_len);
	if (!image->tree || image->tree_len > (2u << 20)) {
		snprintf(err, errlen, "cannot read %s (2 MiB at most)", tree);
		return false;
	}
	image->tree_address = C33_GUEST_BASE + (uint32_t)ram_size - (4u << 20);
	image->framebuffer = C33_GUEST_BASE + (uint32_t)ram_size - C33_FRAMEBUFFER_SIZE;
	if (!patch_tree(image->tree, image->tree_len, (uint32_t)ram_size, image->framebuffer)) {
		snprintf(err, errlen, "%s has no memory node with one address and size cell", tree);
		return false;
	}
	for (unsigned i = 0; i < image->nsegments; i++) {
		const struct c33_segment *s = &image->segments[i];

		if (s->paddr < image->tree_address + image->tree_len &&
		    image->tree_address < s->paddr + s->memsz) {
			snprintf(err, errlen, "segment %u overlaps the device tree at %#x", i,
				 image->tree_address);
			return false;
		}
	}
	return true;
}
