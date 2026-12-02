/*
 * Copyright (c) 2009 Openmoko Inc.
 *
 * Authors   Daniel Mack <daniel@caiaq.de>
 *           Christopher Hall <hsw@openmoko.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "standard.h"

#include <string.h>

#include "serial.h"
#include "file.h"
#include "elf32.h"
#include "timer.h"
#include "LCD.h"
#include "watchdog.h"

// 0 = no-debugging
// 1 = serious errors
// 2 = section data
// 3 = messages for things that should not fail

//#define DEBUG_LEVEL 3
#define DEBUG_LEVEL 1

#define DEBUG_ELF(level, format...)             \
	do {                                    \
		if (level <= DEBUG_LEVEL) {     \
			Serial_printf(format);  \
		}                               \
	} while (0)

#define ET_EXEC		2
#define EM_C33		0x6b

#define ELFMAG0		0x7f
#define ELFMAG1		0x45
#define ELFMAG2		0x4c
#define ELFMAG3		0x46

typedef struct {
	uint8_t  e_ident[16];	        // ELF "magic number"
	uint16_t e_type;		// Identifies object file type
	uint16_t e_machine;		// Specifies required architecture
	uint32_t e_version;		// Identifies object file version
	uint32_t e_entry;		// Entry point virtual address
	uint32_t e_phoff;		// Program header table file offset
	uint32_t e_shoff;		// Section header table file offset
	uint32_t e_flags;		// Processor-specific flags
	uint16_t e_ehsize;		// ELF header size in bytes
	uint16_t e_phentsize;	        // Program header table entry size
	uint16_t e_phnum;		// Program header table entry count
	uint16_t e_shentsize;           // Section header table entry size
	uint16_t e_shnum;		// Section header table entry count
	uint16_t e_shstrndx;		// Section header string table index
} __attribute__((packed)) elf32_hdr;

typedef struct {
	uint32_t sh_name;		// Section name, index in string tbl
	uint32_t sh_type;		// Type of section
	uint32_t sh_flags;		// Miscellaneous section attributes
	uint32_t sh_addr;		// Section virtual addr at execution
	uint32_t sh_offset;		// Section file offset
	uint32_t sh_size;		// Size of section in bytes
	uint32_t sh_link;		// Index of another section
	uint32_t sh_info;		// Additional section information
	uint32_t sh_addralign;	        // Section alignment
	uint32_t sh_entsize;		// Entry size if section holds table
} __attribute__((packed)) elf32_sec;

typedef struct {
	uint32_t p_type;		// Segment type
	uint32_t p_offset;		// Segment file offset
	uint32_t p_vaddr;		// Segment virtual address
	uint32_t p_paddr;		// Segment load address
	uint32_t p_filesz;		// Segment size in file
	uint32_t p_memsz;		// Segment size in memory
	uint32_t p_flags;		// Segment flags
	uint32_t p_align;		// Segment alignment
} __attribute__((packed)) elf32_phdr;

#define PT_LOAD		1		// Loadable program segment

// sh_type

#define SHT_NULL	0		// Section header table entry unused
#define SHT_PROGBITS	1		// Program specific (private) data
#define SHT_SYMTAB	2		// Link editing symbol table
#define SHT_STRTAB	3		// A string table
#define SHT_RELA	4		// Relocation entries with addends
#define SHT_HASH	5		// A symbol hash table
#define SHT_DYNAMIC	6		// Information for dynamic linking
#define SHT_NOTE	7		// Information that marks file
#define SHT_NOBITS	8		// Section occupies no space in file
#define SHT_REL		9		// Relocation entries, no addends
#define SHT_SHLIB	10		// Reserved, unspecified semantics
#define SHT_DYNSYM	11		// Dynamic linking symbol table

// sh_flags

#define SHF_WRITE            (1 << 0)   // Writable
#define SHF_ALLOC            (1 << 1)   // Occupies memory during execution
#define SHF_EXECINSTR        (1 << 2)   // Executable
#define SHF_MERGE            (1 << 4)   // Might be merged
#define SHF_STRINGS          (1 << 5)   // Contains nul-terminated strings
#define SHF_INFO_LINK        (1 << 6)   // `sh_info' contains SHT index
#define SHF_LINK_ORDER       (1 << 7)   // Preserve order after combining
#define SHF_OS_NONCONFORMING (1 << 8)   // Non-standard OS specific handling required
#define SHF_GROUP            (1 << 9)   // Section is member of a group
#define SHF_TLS              (1 << 10)  // Section hold thread-local data
#define SHF_MASKOS           0x0ff00000 // OS-specific.
#define SHF_MASKPROC         0xf0000000 // Processor-specific
#define SHF_ORDERED          (1 << 30)  // Special ordering requirement (Solaris).
#define SHF_EXCLUDE          (1 << 31)  // Section is excluded unless
					// referenced or allocated (Solaris)

ELF32_Timing ELF32_timing;

ELF32_ErrorType ELF32_load(uint32_t *execution_address,
			   uint32_t *highest_free_address,
			   const char *filename)
{
	ELF32_Timing *timing = &ELF32_timing;
	unsigned long mark;
	Watchdog_KeepAlive(WATCHDOG_KEY);
	int rc = ELF32_OK;
	*highest_free_address = 0; // lowest possible address

	if (NULL == execution_address || NULL == filename) {
		DEBUG_ELF(1, "ELF: null address\n");
		return ELF32_NULL_ADDRESS;
	}

	int boot_slot = File_boot_begin(3);
	memset(timing, 0, sizeof(*timing));
	mark = Timer_get();
	int handle = File_open(filename, FILE_OPEN_READ);
	timing->open = Timer_get() - mark;
	if (handle < 0) {
		DEBUG_ELF(1, "ELF: open file '%s' error = %d\n", filename, handle);
		File_boot_end(boot_slot);
		return ELF32_OPEN_FAIL;
	}

	elf32_hdr hdr;
	ssize_t n;
	/* Section headers live after the payload. Avoid repeatedly walking the
	 * FAT chain when seeking between them and the sections they describe.
	 * A heavily fragmented image simply falls back to ordinary seeks. */
	unsigned long seek_table[128];
	mark = Timer_get();
	timing->map_result = File_fastseek(handle, seek_table,
					   SizeOfArray(seek_table));
	timing->map_entries = seek_table[0];
	timing->map = Timer_get() - mark;
	mark = Timer_get();
	n = File_read(handle, &hdr, sizeof(hdr));
	if (n < 0) {
		DEBUG_ELF(3,"ELF: read header error = %ld\n", n);
		rc = ELF32_INVALID_HEADER;
		goto abort_close;
	}
	if (sizeof(hdr) != n) {
		DEBUG_ELF(3, "ELF: read header size mismatch: %ld != %d\n", n, sizeof(hdr));
		rc = ELF32_INVALID_HEADER;
		goto abort_close;
	}

	if (hdr.e_ident[0] != ELFMAG0 ||
	    hdr.e_ident[1] != ELFMAG1 ||
	    hdr.e_ident[2] != ELFMAG2 ||
	    hdr.e_ident[3] != ELFMAG3) {
		DEBUG_ELF(3, "ELF: invalid magic\n");
		rc = ELF32_INVALID_MAGIC_NUMBER;
		goto abort_close;
	}

	if (hdr.e_type != ET_EXEC) {
		DEBUG_ELF(3, "ELF: invalid file type: %u != ET_EXEC (%u)\n", hdr.e_type, ET_EXEC);
		rc = ELF32_FILE_TYPE;
		goto abort_close;
	}

	if (hdr.e_machine != EM_C33) {
		DEBUG_ELF(3, "ELF: invalid machine: %u != EM_C33 (%u)\n", hdr.e_machine, EM_C33);
		rc = ELF32_MACHINE_TYPE;
		goto abort_close;
	}

	/* Zero-initialised sections are cleared where they run, by their
	 * section headers, which name each one (the frame buffer among them),
	 * and before the code loads, so that the loading message is up. */
	int i;
	for (i = 0; i < hdr.e_shnum; i++) {
		Watchdog_KeepAlive(WATCHDOG_KEY);
		elf32_sec sec;
		File_lseek(handle, hdr.e_shoff + sizeof(sec) * i);
		n = File_read(handle, &sec, sizeof(sec));
		if (n < 0) {
			DEBUG_ELF(3, "ELF: section read: error=%ld\n", n);
			rc = ELF32_DATA_READ_FAIL;  // a skipped section is a partial load
			goto abort_close;
		} else if (n != sizeof(sec)) {
			DEBUG_ELF(3, "ELF: section read: read=%ld expected=%u\n",
				  n, sizeof(sec));
			rc = ELF32_DATA_READ_FAIL;
			goto abort_close;
		}

		switch (sec.sh_type) {

		case SHT_PROGBITS:		// loaded by the program headers below
			break;

		case SHT_NOBITS:
		{
			DEBUG_ELF(2, "ZERO: 0x%08lx %08lx\n", sec.sh_addr, sec.sh_size);
			uint32_t end = sec.sh_addr + sec.sh_size;
			if (end > *highest_free_address) {
				*highest_free_address = end;
			}

			unsigned long zero_mark = Timer_get();
			memset((uint8_t *) sec.sh_addr, 0, sec.sh_size);
			timing->zero += Timer_get() - zero_mark;
			/* Applications reserve the shared LCD buffer as NOBITS. Keep
			 * progress visible after clearing it, while loading their code. */
			extern char __START_FrameBuffer;
			if (sec.sh_addr == (uint32_t)&__START_FrameBuffer &&
			    sec.sh_size == LCD_BUFFER_SIZE_BYTES)
				LCD_StartupMessage();
		}
		break;

		default:
			DEBUG_ELF(3, "????: type = %lu\n", sec.sh_type);
			break;
		}
	}


	/* The file's contents go where the program headers load them, at each
	 * segment's load address (p_paddr): a section linked to run elsewhere,
	 * the kernel's A0 RAM code or a code overlay in IVRAM, is stored in
	 * SDRAM and copied to where it runs by the program itself. */
	for (i = 0; i < hdr.e_phnum; i++) {
		Watchdog_KeepAlive(WATCHDOG_KEY);
		elf32_phdr ph;
		File_lseek(handle, hdr.e_phoff + sizeof(ph) * i);
		n = File_read(handle, &ph, sizeof(ph));
		if (n != sizeof(ph)) {
			DEBUG_ELF(3, "ELF: program header read: read=%ld expected=%u\n",
				  n, sizeof(ph));
			rc = ELF32_DATA_READ_FAIL;
			goto abort_close;
		}
		if (ph.p_type != PT_LOAD)
			continue;
		uint32_t end = ph.p_paddr + ph.p_memsz;
		if (end > *highest_free_address) {
			*highest_free_address = end;
		}
		if (0 == ph.p_filesz)
			continue;
		File_lseek(handle, ph.p_offset);
		n = File_read(handle, (void *)ph.p_paddr, ph.p_filesz);
		if (n < 0) {
			DEBUG_ELF(1, "ELF: PT_LOAD read: error=%ld\n", n);
			rc = ELF32_DATA_READ_FAIL;
			goto abort_close;
		} else if (n != ph.p_filesz) {
			DEBUG_ELF(1, "ELF: PT_LOAD read: read=%ld expected=%lu\n",
				  n, ph.p_filesz);
			rc = ELF32_DATA_READ_FAIL;
			goto abort_close;
		}
		DEBUG_ELF(2, "LOAD: 0x%08lx %08lx %08lx\n", ph.p_paddr, ph.p_filesz, ph.p_memsz);
	}

	DEBUG_ELF(2, "EXEC: 0x%08lx\n", hdr.e_entry);

	*execution_address = hdr.e_entry;

// make sure every thing is cleaned up if the load fails fail
abort_close:
	timing->sections = Timer_get() - mark - timing->zero;
	File_close(handle);
	File_boot_end(boot_slot);
	Watchdog_KeepAlive(WATCHDOG_KEY);

	return rc;
}
