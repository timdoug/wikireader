/* Definitions of target machine for GNU compiler.  Seiko Epson C33
   Copyright (C) 1996-2026 Free Software Foundation, Inc.
   Contributed by Jeff Law (law@cygnus.com).

   This file is part of GCC.

   GCC is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3, or (at your option)
   any later version.

   GCC is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   Under Section 7 of GPL version 3, you are granted additional
   permissions described in the GCC Runtime Library Exception, version
   3.1, as published by the Free Software Foundation.

   You should have received a copy of the GNU General Public License and
   a copy of the GCC Runtime Library Exception along with this program;
   see the files COPYING3 and COPYING.RUNTIME respectively.  If not, see
   <http://www.gnu.org/licenses/>.  */

#ifndef GCC_C33_H
#define GCC_C33_H

#undef LIB_SPEC
#define LIB_SPEC "%{!shared:%{!symbolic:--start-group -lc -lgcc --end-group}}"

#undef ENDFILE_SPEC
#undef LINK_SPEC
#undef STARTFILE_SPEC
#undef ASM_SPEC

/* C33ext has one hard-float convention for every scalar FP call.  */
#define TARGET_SOFT_FLOAT	(!TARGET_C33_MMU)

/* Both word instructions return 32 for zero, including when expanded
   directly from their respective optabs.  */
#define CLZ_DEFINED_VALUE_AT_ZERO(MODE, VALUE) \
  (TARGET_C33_MMU && (MODE) == SImode ? ((VALUE) = 32, 2) : 0)
#define CTZ_DEFINED_VALUE_AT_ZERO(MODE, VALUE) \
  CLZ_DEFINED_VALUE_AT_ZERO (MODE, VALUE)

/* e3v5 hardware loop, and its 64-bit alignment option.  */
#define TARGET_LOOP		0
#define TARGET_8BYTE_ALIGN	0

/* NEC core variants.  Nothing gates on these any more; they are here only
   so the few remaining cost calculations still compile.  */
#define TARGET_C33E		0
#define TARGET_C33E_UP		0
#define TARGET_C33E2_UP		0
#define TARGET_C33E2V3_UP	0
#define TARGET_C33E3V5_UP	0

/* The C33 core variant, selected by -mc33 / -mc33adv / -mc33pe (or -mcore=).
   The WikiReader is a PE.  This replaces the V850 e/e1/e2/e2v3/e3v5 ladder
   the port was forked from -- those were NEC cores, not Epson ones, and
   nothing in this backend gates on them any more.  */

#define TARGET_C33_STD  (c33_selected_core == C33_CORE_STD)
#define TARGET_C33_ADV  (c33_selected_core == C33_CORE_ADV)
/* The extended core runs every PE instruction.  */
#define TARGET_C33_PE   (c33_selected_core == C33_CORE_PE \
			 || c33_selected_core == C33_CORE_MMU)
#define TARGET_C33_MMU  (c33_selected_core == C33_CORE_MMU)

/* The C33 Linux ELF ABI of the extended core (kv260/MMU.md): -msep-data
   code in which every function that reaches %r15 computes it at entry,
   PC-relative, and function pointers are plain entry addresses.  */
#define TARGET_ENTRY_DP (TARGET_C33_MMU && TARGET_SEP_DATA && !TARGET_FDPIC)

/* A call to another module returns with that module's %r15, so the caller
   restores its own: FDPIC, and the C33 Linux ELF ABI.  */
#define TARGET_MODULE_DP (TARGET_FDPIC || TARGET_ENTRY_DP)

/* Pass the core through to the assembler, which needs it to pick the right
   opcode table -- the ADV and PE cores have instructions the base core does
   not.  There is no -mc33: the base core is the assembler's default, and
   passing it is rejected as an ambiguous prefix of -mc33adv/-mc33pe.

   Both spellings are matched because -mc33pe is an Alias of -mcore=.  */
#define ASM_SPEC \
  "%{mc33adv|mcore=c33adv:-mc33adv} %{mc33pe|mcore=c33pe:-mc33pe} " \
  "%{mc33mmu|mcore=c33mmu:-mc33mmu} " \
  ASM_FDPIC_SPEC

/* FDPIC or not, for the assembler; a Linux assembler makes FDPIC objects
   unless told otherwise (linux.h).  */
#define ASM_FDPIC_SPEC "%{mfdpic:-mfdpic}"

#define LINK_SPEC ""
#define CPP_SPEC ""

#define TARGET_CPU_CPP_BUILTINS()		\
  do						\
    {						\
      builtin_define ("__c33");			\
      builtin_define ("__c33__");		\
      builtin_assert ("machine=c33");		\
      builtin_assert ("cpu=c33");		\
      if (TARGET_C33_ADV)			\
	builtin_define ("__c33adv__");		\
      if (TARGET_C33_PE)			\
	builtin_define ("__c33pe__");		\
      if (TARGET_C33_MMU)			\
	builtin_define ("__c33mmu__");		\
      if (TARGET_EXT_32)			\
	builtin_define ("__C33_EDDA32__");	\
      if (TARGET_SEP_DATA)			\
	builtin_define ("__C33_SEP_DATA__");	\
      if (TARGET_FDPIC)				\
	{					\
	  builtin_define ("__FDPIC__");		\
	  builtin_define ("__C33_FDPIC__");	\
	}					\
      if (!TARGET_C33_MMU)			\
	builtin_define ("__NO_FPU__");		\
    }						\
  while (0)



/* Target machine storage layout */

/* Define this if most significant bit is lowest numbered
   in instructions that operate on numbered bit-fields.
   This is not true on the C33.  */
#define BITS_BIG_ENDIAN 0

/* Define this if most significant byte of a word is the lowest numbered.  */
/* This is not true on the C33.  */
#define BYTES_BIG_ENDIAN 0

/* Define this if most significant word of a multiword number is lowest
   numbered.
   This is not true on the C33.  */
#define WORDS_BIG_ENDIAN 0

/* Width of a word, in units (bytes).  */
#define UNITS_PER_WORD		4

/* Define this macro if it is advisable to hold scalars in registers
   in a wider mode than that declared by the program.  In such cases,
   the value is constrained to be within the bounds of the declared
   type, but kept valid in the wider mode.  The signedness of the
   extension may differ from that of the type.

   Some simple experiments have shown that leaving UNSIGNEDP alone
   generates the best overall code.  */

#define PROMOTE_MODE(MODE,UNSIGNEDP,TYPE)  \
  if (GET_MODE_CLASS (MODE) == MODE_INT \
      && GET_MODE_SIZE (MODE) < 4)      \
    { (MODE) = SImode; }

/* Allocation boundary (in *bits*) for storing arguments in argument list.  */
#define PARM_BOUNDARY		32

/* The stack goes in 32-bit lumps.  */
#define STACK_BOUNDARY 		BIGGEST_ALIGNMENT

/* Keep the caller's outgoing-argument base 16-byte aligned.  A call pushes
   one return-address word, so the backend rounds normal frames such that the
   post-prologue stack pointer (and hence outgoing argument area) regains this
   alignment.  This is needed for explicitly over-aligned stack arguments.  */
#define PREFERRED_STACK_BOUNDARY 128

/* Allocation boundary (in *bits*) for the code of a function.
   16 is the minimum boundary; 32 would give better performance.  */
/* Instructions are 2-byte aligned (core manual 5.1).  */
/* Under the C33 Linux ELF ABI a function starts with a word that must be
   aligned (c33_output_function_prologue).  */
#define FUNCTION_BOUNDARY 	(TARGET_ENTRY_DP ? 32 : 16)

/* No data type wants to be aligned rounder than this.  */
#define BIGGEST_ALIGNMENT	32

/* Alignment of field after `int : 0' in a structure.  */
#define EMPTY_FIELD_BOUNDARY 32

/* No structure field wants to be aligned rounder than this.  */
#define BIGGEST_FIELD_ALIGNMENT BIGGEST_ALIGNMENT

/* The extended core loads and stores a halfword or word at any address in
   RAM (kv260/MMU.md 8.2).  Every other core raises an exception.  */
#define STRICT_ALIGNMENT  (!TARGET_C33_MMU)

/* Word-align arrays of bytes, as SPARC, MIPS and SH do: a word loop over a
   buffer needs no byte prologue, and a byte array a program uses as words
   does not fault for landing on an odd address.  GCC applies it only to
   definitions that bind locally, so it changes no interface.  */
#define DATA_ALIGNMENT(TYPE, ALIGN)				\
  (TREE_CODE (TYPE) == ARRAY_TYPE				\
   && TYPE_MODE (TREE_TYPE (TYPE)) == QImode			\
   && (ALIGN) < BITS_PER_WORD ? BITS_PER_WORD : (ALIGN))

/* Define this as 1 if `char' should by default be signed; else as 0.

   On the C33, loads do sign extension, so make this default.  */
#define DEFAULT_SIGNED_CHAR 1

#undef  SIZE_TYPE
#define SIZE_TYPE "unsigned int"

#undef  PTRDIFF_TYPE
#define PTRDIFF_TYPE "int"

#undef  WCHAR_TYPE
#define WCHAR_TYPE "long int"

#undef  WCHAR_TYPE_SIZE
#define WCHAR_TYPE_SIZE BITS_PER_WORD

/* Standard register usage.  */

/* Number of actual hardware registers.
   The hardware registers are assigned numbers for the compiler
   from 0 to just below FIRST_PSEUDO_REGISTER.

   All registers that the compiler knows about must be given numbers,
   even those that are not normally considered general registers.  */

/* The C33 has sixteen general registers %r0-%r15 (core manual table 2.9.1.1)
   plus the special registers reachable with ld.w %rd,%ss / ld.w %sd,%rs
   (table 2.9.2.1).  We model the ones the compiler needs:

     0-15  %r0-%r15   general registers
       16  %sp        stack pointer
       17  %alr       multiply result, low 32 bits
       18  %ahr       multiply result, high 32 bits
       19  CC         PSR condition flags (N, Z, V, C), for MODE_CC
       20  .fp        virtual frame pointer, always eliminated
       21  .ap        virtual arg pointer, always eliminated
       22  %pc        return address column, fixed
    23-38  %d0-%d15   scalar views of %v0-%v15 on C33ext

   Register roles, from the ABI (see host-tools/toolchain-c33/gcc/ABI.md):

     %r0-%r3    callee-saved
     %r4-%r5    return value (%r4 low, %r5 high)
     %r6-%r9    first four arguments
     %r10-%r14  call-clobbered scratch; %r13 is the static chain
     %r15       default data area pointer (__dp)
     %v0-%v7    scalar FP arguments, result in %v0
     %v8-%v11   callee-saved, all four words
     %v12-%v15  call-clobbered scratch  */

#define FIRST_FP_REGNUM 23
#define C33_FP_ARG_REGS 8
#define FIRST_PSEUDO_REGISTER 39
#define C33_FP_REGNO_P(R) IN_RANGE ((R), FIRST_FP_REGNUM, FIRST_PSEUDO_REGISTER - 1)

/* 1 for registers that have pervasive standard uses
   and are not available for the register allocator.

   Only %r15 is reserved among the general registers: it is the base for
   %r15-relative addressing of the default data area.  Under -medda32 nothing
   uses it, and TARGET_CONDITIONAL_REGISTER_USAGE frees it.

   Note %r10-%r14 are allocatable here where the 3.3.2 backend fixed them.
   They are call-clobbered in the original ABI and the hand-written assembly
   in samo-lib only ever uses them as scratch inside a routine, so allocating
   them changes no interface -- it just gives us 15 usable registers
   instead of 10.  */

#define FIXED_REGISTERS \
  { 0, 0, 0, 0, 0, 0, 0, 0, \
    0, 0, 0, 0, 0, 0, 0, 1, \
    1, 1, 1, 1, 1, 1, 1, \
    0, 0, 0, 0, 0, 0, 0, 0, \
    0, 0, 0, 0, 0, 0, 0, 0 }

/* 1 for registers not available across function calls.
   These must include the FIXED_REGISTERS and also any
   registers that can be used without being saved.
   The latter must include the registers where values are returned
   and the register where structure-value addresses are passed.
   Aside from that, you can include as many other registers as you
   like.

   All cores preserve %r0-%r3.  C33ext also preserves the full width
   of %v8-%v11.  The other cores fix the entire FP bank in
   c33_conditional_register_usage.  */

#define CALL_USED_REGISTERS \
  { 0, 0, 0, 0, 1, 1, 1, 1, \
    1, 1, 1, 1, 1, 1, 1, 1, \
    1, 1, 1, 1, 1, 1, 1, \
    1, 1, 1, 1, 1, 1, 1, 1, \
    0, 0, 0, 0, 1, 1, 1, 1 }

/* A caller knows the width of a live scalar.  A callee has to preserve
   every lane, regardless of the width it writes.  */
#define HARD_REGNO_CALLER_SAVE_MODE(R, N, MODE) \
  (C33_FP_REGNO_P (R) && ((MODE) == SFmode || (MODE) == DFmode) \
   ? machine_mode (MODE) : choose_hard_reg_mode ((R), (N), nullptr))

/* List the order in which to allocate registers.  Each register must be
   listed once, even those in FIXED_REGISTERS.

   Prefer low callee-saved registers so dense saves can use the smallest
   pushn/popn block.  */

/* Prefer the call-clobbered registers, so leaf functions need no prologue,
   and only then fall back on the callee-saved ones.  */

#define REG_ALLOC_ORDER							\
{									\
   4,  5,				/* return value */		\
   6,  7,  8,  9,			/* argument registers */	\
  10, 11, 12, 13, 14,			/* call-clobbered scratch */	\
   0,  1,  2,  3,			/* callee-saved */		\
  15,					/* %r15, the data pointer */	\
  23, 24, 25, 26, 27, 28, 29, 30,	/* %d0-%d7 */			\
  35, 36, 37, 38, 31, 32, 33, 34,	/* scratch, then saved */	\
  16, 17, 18, 19, 20, 21, 22		/* fixed */	\
}


/* Define the classes of registers for register constraints in the
   machine description.  Also define ranges of constants.

   One of the classes must always be named ALL_REGS and include all hard regs.
   If there is more than one class, another class must be named NO_REGS
   and contain no registers.

   The name GENERAL_REGS must be the name of a class (or an alias for
   another name such as ALL_REGS).  This is the class of registers
   that is allowed by "g" or "r" in a register constraint.
   Also, registers outside this class are allocated only when
   instructions express preferences for them.

   The classes must be numbered in nondecreasing order; that is,
   a larger-numbered class must never be contained completely
   in a smaller-numbered class.

   For any two classes, it is very desirable that there be another
   class that represents their union.  */

enum reg_class
{
  NO_REGS, SIBCALL_REGS, SAVED_REGS, GENERAL_REGS,
  SP_REGS, BASE_REGS, FP_REGS, ALL_REGS, LIM_REG_CLASSES
};

#define N_REG_CLASSES (int) LIM_REG_CLASSES

/* Give names of register classes as strings for dump file.  */

#define REG_CLASS_NAMES							\
{ "NO_REGS", "SIBCALL_REGS", "SAVED_REGS",	\
  "GENERAL_REGS", "SP_REGS", "BASE_REGS", "FP_REGS", "ALL_REGS" }

/* Define which registers fit in which classes.
   This is an initializer for a vector of HARD_REG_SET
   of length N_REG_CLASSES.  */

/* Stack addresses and frame elimination require %sp in BASE_REGS.
   Only general registers can hold integer operands.  */
#define REG_CLASS_CONTENTS                     \
{                                              \
  { 0x00000000 }, /* NO_REGS       */          \
  { 0x00004000 }, /* SIBCALL_REGS: %r14 */     \
  { 0x0000000f }, /* SAVED_REGS: %r0-%r3, callee-saved */ \
  { 0x0030ffff }, /* GENERAL_REGS: %r0-%r15 + .fp/.ap */ \
  { 0x00010000 }, /* SP_REGS:      %sp */      \
  { 0x0031ffff }, /* BASE_REGS:    GENERAL_REGS + %sp */ \
  { 0xff800000, 0x7f }, /* FP_REGS: %d0-%d15 */ \
  { 0xffffffff, 0x7f }, /* ALL_REGS */          \
}

/* The same information, inverted:
   Return the class number of the smallest class containing
   reg number REGNO.  This could be a conditional expression
   or could index an array.  */

/* The virtual frame and arg pointers must report GENERAL_REGS: they appear
   in ordinary insns until reload eliminates them, so the patterns have to
   accept them.  */
#define REGNO_REG_CLASS(REGNO)						\
  (C33_FP_REGNO_P (REGNO) ? FP_REGS					\
   : (REGNO) == STACK_POINTER_REGNUM ? SP_REGS				\
   : (REGNO) == 14 ? SIBCALL_REGS					\
   : ((REGNO) < 16 || (REGNO) == FRAME_POINTER_REGNUM			\
      || (REGNO) == ARG_POINTER_REGNUM) ? GENERAL_REGS : NO_REGS)

/* The class value for index registers, and the one for base regs.  */

#define INDEX_REG_CLASS NO_REGS
#define BASE_REG_CLASS  BASE_REGS

/* Macros to check register numbers against specific register classes.  */

/* These assume that REGNO is a hard or pseudo reg number.
   They give nonzero only if REGNO is a hard reg of the suitable class
   or a pseudo reg currently allocated to a suitable hard reg.
   Since they use reg_renumber, they are safe only once reg_renumber
   has been allocated, which happens in reginfo.cc during register
   allocation.  */

/* %r0-%r15 can be a memory base via [%rb], and %sp via [%sp+imm6] (core
   manual 5.5.3/5.5.5).  The frame and arg pointers are eliminated into one
   of those, so they must be accepted too.  alr/ahr/cc cannot be bases.  */

#define REGNO_OK_FOR_BASE_P(regno)					\
  ((regno) < 16								\
   || (regno) == STACK_POINTER_REGNUM					\
   || (regno) == FRAME_POINTER_REGNUM					\
   || (regno) == ARG_POINTER_REGNUM					\
   || (unsigned) reg_renumber[regno] < 16				\
   || reg_renumber[regno] == STACK_POINTER_REGNUM)

#define REGNO_OK_FOR_INDEX_P(regno) 0

/* Convenience wrappers around insn_const_int_ok_for_constraint.  */

#define CONST_OK_FOR_I(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_I)
#define CONST_OK_FOR_J(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_J)
#define CONST_OK_FOR_K(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_K)
#define CONST_OK_FOR_L(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_L)
#define CONST_OK_FOR_M(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_M)
#define CONST_OK_FOR_N(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_N)
#define CONST_OK_FOR_O(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_O)
#define CONST_OK_FOR_W(VALUE) \
  insn_const_int_ok_for_constraint (VALUE, CONSTRAINT_W)

/* Stack layout; function entry, exit and calling.  */

/* Define this if pushing a word on the stack
   makes the stack pointer a smaller address.  */

#define STACK_GROWS_DOWNWARD 1

/* Define this to nonzero if the nominal address of the stack frame
   is at the high-address end of the local variables;
   that is, each additional local variable allocated
   goes at a more negative offset in the frame.  */

#define FRAME_GROWS_DOWNWARD 1

/* Offset of first parameter from the argument pointer register value.  */
/* Is equal to the size of the saved fp + pc, even if an fp isn't
   saved since the value is used before we know.  */

#define FIRST_PARM_OFFSET(FNDECL) 0

/* Specify the registers used for certain standard purposes.
   The values of these macros are register numbers.  */

/* Register to use for pushing function arguments.  */
#define STACK_POINTER_REGNUM 16

/* Base register for access to local variables of the function.  */
#define FRAME_POINTER_REGNUM 20


/* On some machines the offset between the frame pointer and starting
   offset of the automatic variables is not known until after register
   allocation has been done (for example, because the saved registers
   are between these two locations).  On those machines, define
   `FRAME_POINTER_REGNUM' the number of a special, fixed register to
   be used internally until the offset is known, and define
   `HARD_FRAME_POINTER_REGNUM' to be actual the hard register number
   used for the frame pointer.

   You should define this macro only in the very rare circumstances
   when it is not possible to calculate the offset between the frame
   pointer and the automatic variables until after register
   allocation has been completed.  When this macro is defined, you
   must also indicate in your definition of `ELIMINABLE_REGS' how to
   eliminate `FRAME_POINTER_REGNUM' into either
   `HARD_FRAME_POINTER_REGNUM' or `STACK_POINTER_REGNUM'.

   Do not define this macro if it would be the same as
   `FRAME_POINTER_REGNUM'.  */
#undef  HARD_FRAME_POINTER_REGNUM
#define HARD_FRAME_POINTER_REGNUM 3

/* Base register for access to arguments of the function.  */
#define ARG_POINTER_REGNUM 21

/* Register in which static-chain is passed to a function.
   This must be a call used register.  */
/* The static chain is in %r13: arguments reach %r12 at most (a 16-byte
   complex value based at %r9), and the callee's __dp prologue writes only
   %r14 and %r15.  */
#define STATIC_CHAIN_REGNUM 13

/* libgcc's __clear_cache: fence on the extended core (the clear_cache
   pattern in c33.md).  */
#if defined (IN_LIBGCC2) && defined (__c33mmu__)
#define CLEAR_INSN_CACHE(BEG, END) __asm__ __volatile__ ("fence" ::: "memory")
#endif

/* If defined, this macro specifies a table of register pairs used to
   eliminate unneeded registers that point into the stack frame.  If
   it is not defined, the only elimination attempted by the compiler
   is to replace references to the frame pointer with references to
   the stack pointer.

   The definition of this macro is a list of structure
   initializations, each of which specifies an original and
   replacement register.

   On some machines, the position of the argument pointer is not
   known until the compilation is completed.  In such a case, a
   separate hard register must be used for the argument pointer.
   This register can be eliminated by replacing it with either the
   frame pointer or the argument pointer, depending on whether or not
   the frame pointer has been eliminated.

   In this case, you might specify:
        #define ELIMINABLE_REGS  \
        {{ARG_POINTER_REGNUM, STACK_POINTER_REGNUM}, \
         {ARG_POINTER_REGNUM, FRAME_POINTER_REGNUM}, \
         {FRAME_POINTER_REGNUM, STACK_POINTER_REGNUM}}

   Note that the elimination of the argument pointer with the stack
   pointer is specified first since that is the preferred elimination.  */

#define ELIMINABLE_REGS							\
{{ FRAME_POINTER_REGNUM, STACK_POINTER_REGNUM },			\
 { FRAME_POINTER_REGNUM, HARD_FRAME_POINTER_REGNUM },			\
 { ARG_POINTER_REGNUM,	 STACK_POINTER_REGNUM },			\
 { ARG_POINTER_REGNUM,   HARD_FRAME_POINTER_REGNUM }}			\

/* This macro returns the initial difference between the specified pair
   of registers.  */

/* The stack on entry looks like

       [sp_entry + 4 + 4n]   incoming stack argument n
       [sp_entry + 4]        first incoming stack argument
       [sp_entry]            return address, pushed by call (manual 2.4.4)

   and the prologue then pushes the callee-saved block and carves out the
   local frame.  The arg pointer denotes the first stack argument, so its
   distance to %sp includes that extra return-address word -- a word the
   V850, which keeps the return address in r31, does not have.  */

#define INITIAL_ELIMINATION_OFFSET(FROM, TO, OFFSET)			\
{									\
  if ((FROM) == FRAME_POINTER_REGNUM)					\
    (OFFSET) = c33_frame_locals_size (get_frame_size ())		\
	       + crtl->outgoing_args_size;				\
  else if ((FROM) == ARG_POINTER_REGNUM)				\
    (OFFSET) = compute_frame_size (get_frame_size ())	\
	       + UNITS_PER_WORD;					\
  else									\
    gcc_unreachable ();							\
}

/* Keep the stack pointer constant throughout the function.  */
#define ACCUMULATE_OUTGOING_ARGS 1

#define RETURN_ADDR_RTX(COUNT, FP) c33_return_addr (COUNT)

/* Define a data type for recording info about an argument list
   during the scan of that argument list.  This data type should
   hold all necessary information about the function itself
   and about the args processed so far, enough to enable macros
   such as FUNCTION_ARG to determine where the next arg should go.  */

#define CUMULATIVE_ARGS struct cum_arg
struct cum_arg
{
  int nbytes;
  unsigned int fp_slots;
};

/* Initialize a variable CUM of type CUMULATIVE_ARGS
   for a call to a function whose data type is FNTYPE.
   For a library call, FNTYPE is 0.  */

#define INIT_CUMULATIVE_ARGS(CUM, FNTYPE, LIBNAME, INDIRECT, N_NAMED_ARGS) \
  ((CUM).nbytes = 0, (CUM).fp_slots = 0)

/* Register arguments don't reserve stack space.  */
#define REG_PARM_STACK_SPACE(DECL) 0

/* 1 if N is a possible register number for function argument passing.

   %r6-%r9 are the four documented argument registers, but an argument that
   starts in the last slot is not split -- c33_function_arg hands back a
   register of the argument's full mode, which can run off the end of that
   set.  A long long starting at %r9 occupies %r9:%r10.  A 16-byte
   _Complex long double starting at %r9 reaches %r12.  gcc 3.3.2 does the
   same and its caller and callee agree, so it is the ABI.

   C33ext also passes scalar FP arguments in slots 0-7.  df marks every
   register satisfying it as defined on entry to the function, and that is
   what tells the later passes an incoming argument lives there.  With the
   range stopping at %r9, -frename-registers helped itself to %r10 as a
   scratch in a function whose second _Complex float argument was still
   sitting in %r9:%r10 -- see complex-7, which aborts at -O3 -funroll-loops
   (which implies -frename-registers) and passes without it.  */

#define FUNCTION_ARG_REGNO_P(N) \
  (IN_RANGE ((N), 6, 12) \
   || (TARGET_C33_MMU \
       && IN_RANGE ((N), FIRST_FP_REGNUM, FIRST_FP_REGNUM + C33_FP_ARG_REGS - 1)))

#define DEFAULT_PCC_STRUCT_RETURN 0

/* EXIT_IGNORE_STACK should be nonzero if, when returning from a function,
   the stack pointer does not matter.  The value is tested only in
   functions that have frame pointers.
   No definition is equivalent to always zero.  */

#define EXIT_IGNORE_STACK 1

/* Define this macro as a C expression that is nonzero for registers
   used by the epilogue or the `return' pattern.  */

/* The C33 has no link register: ret pops the return address that call
   pushed (core manual 2.4.4), so the epilogue uses no extra register.  */

#define EPILOGUE_USES(REGNO) 0

/* With -pg, each function calls _mcount (frompc) on entry, with the
   function's return address as the argument. The call is emitted as RTL
   at expand time (c33_profile_hook), after the incoming arguments are
   copied to pseudos, so the arguments are kept across the call. The
   function's own address is the return address of the call to _mcount.  */

#define PROFILE_HOOK(LABEL) c33_profile_hook ()
#define FUNCTION_PROFILER(FILE, LABELNO) ;
#define NO_PROFILE_COUNTERS 1

/* Length in units of the trampoline for entering a nested function.  */

#define TRAMPOLINE_SIZE 24

/* Addressing modes, and classification of registers for them.  */


/* 1 if X is an rtx for a constant that is a valid address.  */

/* ??? This seems too exclusive.  May get better code by accepting more
   possibilities here, in particular, should accept ZDA_NAME SYMBOL_REFs.  */

#define CONSTANT_ADDRESS_P(X) constraint_satisfied_p (X, CONSTRAINT_K)

/* Bare-metal programs keep emulated TLS.  Linux supplies native ELF TLS. */
#define C33_NATIVE_TLS 0

/* Maximum number of registers that can appear in a valid memory address.  */

#define MAX_REGS_PER_ADDRESS 1

/* The core has "ld.<sz> %rd,[%rb]+" and "ld.<sz> [%rb]+,%rs" -- register
   indirect with a post-increment of the transfer size (core manual 5.5.4),
   which is exactly what GCC means by post-increment.  Saying so is what
   turns the auto-inc-dec pass on: TARGET_LEGITIMATE_ADDRESS_P accepting
   POST_INC and output_move_single knowing how to print it are not enough
   on their own, because nothing would ever build the address.

   Leaving this out cost a fifth of every byte-filling loop.  mini-libc's
   memset is the whole of an article load on this device, and its inner
   loop came out as store / add 4 / sub / cmp / branch where gcc 3.3.2
   emitted store-and-increment / sub / cmp / branch.  */
#define HAVE_POST_INCREMENT 1

/* Given a comparison code (EQ, NE, etc.) and the first operand of a COMPARE,
   return the mode to be used for the comparison.

   For floating-point equality comparisons, CCFPEQmode should be used.
   VOIDmode should be used in all other cases.

   For integer comparisons against zero, reduce to CCNOmode or CCZmode if
   possible, to allow for more combinations.  */

#define SELECT_CC_MODE(OP, X, Y)       c33_select_cc_mode (OP, X, Y)

/* The reverse of an ordered floating-point condition includes the
   unordered result, and has a branch.  */
#define REVERSIBLE_CC_MODE(MODE)       ((MODE) == CCFPmode)
#define REVERSE_CONDITION(CODE, MODE) \
  ((MODE) == CCFPmode ? reverse_condition_maybe_unordered (CODE) \
		      : reverse_condition (CODE))

/* Nonzero if access to memory by bytes or half words is no faster
   than accessing full words.  */
#define SLOW_BYTE_ACCESS 1

/* According expr.cc, a value of around 6 should minimize code size, and
   for the C33 series, that's our primary concern.  */
#define MOVE_RATIO(speed) 6

/* A conditional branch costs two cycles when not taken and three when
   taken (C33 PE Core manual, CLK entry for jr<cc>); a delayed branch costs
   two cycles before accounting for its useful delay-slot instruction.
   GCC's default cost of one therefore makes branches look as cheap as an
   ordinary ALU instruction and suppresses profitable range-test folding.
   Keep the size cost at one instruction, but use the architectural minimum
   of two when optimizing for speed.  */
#define BRANCH_COST(speed_p, predictable_p) ((speed_p) ? 2 : 1)

/* xjr<cc> and xjp take a 32-bit displacement, so a branch between the hot
   and cold partitions of a function stays a direct branch; c33.md gives
   every crossing jump that form.  */
#define HAS_LONG_COND_BRANCH 1
#define HAS_LONG_UNCOND_BRANCH 1

/* Indirect calls are expensive, never turn a direct call
   into an indirect call.  */
#define NO_FUNCTION_CSE 1

/* The four different data regions on the c33.  */
typedef enum
{
  DATA_AREA_NORMAL,
  DATA_AREA_SDA,
  DATA_AREA_TDA,
  DATA_AREA_ZDA
} c33_data_area;

#define TEXT_SECTION_ASM_OP  "\t.section .text"
#define DATA_SECTION_ASM_OP  "\t.section .data"
#define BSS_SECTION_ASM_OP   "\t.section .bss"
#define SDATA_SECTION_ASM_OP "\t.section .sdata,\"aw\""
#define SBSS_SECTION_ASM_OP  "\t.section .sbss,\"aw\""

#define SCOMMON_ASM_OP 	       "\t.scomm\t"
#define ZCOMMON_ASM_OP 	       "\t.zcomm\t"
#define TCOMMON_ASM_OP 	       "\t.tcomm\t"

/* Share imported addresses in the Linux ELF constant pool.  */
#define ASM_OUTPUT_SYMBOL_REF(FILE, X) c33_output_symbol_ref (FILE, X)
#define ASM_OUTPUT_SPECIAL_POOL_ENTRY(FILE, X, MODE, ALIGN, LABEL, DONE) \
  do { if (c33_output_shared_address (FILE, X, MODE)) goto DONE; } while (0)

/* The C33 assembler comments with ";", not "#".  */
#define ASM_COMMENT_START ";"

/* Output to assembler file text saying following lines
   may contain character constants, extra white space, comments, etc.  */

#define ASM_APP_ON ";APP\n"

/* Output to assembler file text saying following lines
   no longer contain unusual constructs.  */

#define ASM_APP_OFF ";NO_APP\n"

/* The EPSON toolchain emits C symbols unadorned -- samo-lib's hand-written
   assembly declares e.g. ".global exit", not "_exit".  */
#undef  USER_LABEL_PREFIX
#define USER_LABEL_PREFIX ""

/* This says how to output the assembler to define a global
   uninitialized but not common symbol.  */

#define ASM_OUTPUT_ALIGNED_BSS(FILE, DECL, NAME, SIZE, ALIGN) \
  asm_output_aligned_bss ((FILE), (DECL), (NAME), (SIZE), (ALIGN))

#undef  ASM_OUTPUT_ALIGNED_BSS
#define ASM_OUTPUT_ALIGNED_BSS(FILE, DECL, NAME, SIZE, ALIGN) \
  c33_output_aligned_bss (FILE, DECL, NAME, SIZE, ALIGN)

/* This says how to output the assembler to define a global
   uninitialized, common symbol.  */
#undef  ASM_OUTPUT_ALIGNED_COMMON
#undef  ASM_OUTPUT_COMMON
#define ASM_OUTPUT_ALIGNED_DECL_COMMON(FILE, DECL, NAME, SIZE, ALIGN) \
     c33_output_common (FILE, DECL, NAME, SIZE, ALIGN)

/* This says how to output the assembler to define a local
   uninitialized symbol.  */
#undef  ASM_OUTPUT_ALIGNED_LOCAL
#undef  ASM_OUTPUT_LOCAL
#define ASM_OUTPUT_ALIGNED_DECL_LOCAL(FILE, DECL, NAME, SIZE, ALIGN) \
     c33_output_local (FILE, DECL, NAME, SIZE, ALIGN)

/* Globalizing directive for a label.  */
#define GLOBAL_ASM_OP "\t.global "

/* This is how we tell the assembler that two symbols have the same value.  */

#define ASM_OUTPUT_DEF(FILE,NAME1,NAME2) \
  do { assemble_name(FILE, NAME1); 	 \
       fputs(" = ", FILE);		 \
       assemble_name(FILE, NAME2);	 \
       fputc('\n', FILE); } while (0)


/* How to refer to registers in assembler output.
   This sequence is indexed by compiler's hard-register-number (see above).  */

/* The C33 assembler requires a '%' on every register name -- "add %r4,%r5",
   not "add r4,r5".  Carrying the prefix in REGISTER_NAMES rather than in each
   template is what the original toolchain's output looks like, and it means
   an operand printed with %0 comes out right without per-pattern help.

   REGISTER_PREFIX lets asm() register operands be written either way:
   strip_reg_name in varasm.cc drops the prefix before matching.  */

#define REGISTER_PREFIX "%"

#define REGISTER_NAMES						\
{ "%r0",  "%r1",  "%r2",  "%r3",  "%r4",  "%r5",  "%r6",  "%r7", \
  "%r8",  "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15", \
  "%sp", "%alr", "%ahr",  "cc",  ".fp",  ".ap", "%pc", \
  "%d0", "%d1", "%d2", "%d3", "%d4", "%d5", "%d6", "%d7", \
  "%d8", "%d9", "%d10", "%d11", "%d12", "%d13", "%d14", "%d15" }

/* Inline assembly can name the integer data pointer or any SIMD view.  */
#define ADDITIONAL_REGISTER_NAMES \
{ { "dp", 15 }, \
  { "s0", 23 }, { "s1", 24 }, { "s2", 25 }, { "s3", 26 }, \
  { "s4", 27 }, { "s5", 28 }, { "s6", 29 }, { "s7", 30 }, \
  { "s8", 31 }, { "s9", 32 }, { "s10", 33 }, { "s11", 34 }, \
  { "s12", 35 }, { "s13", 36 }, { "s14", 37 }, { "s15", 38 }, \
  { "v0", 23 }, { "v1", 24 }, { "v2", 25 }, { "v3", 26 }, \
  { "v4", 27 }, { "v5", 28 }, { "v6", 29 }, { "v7", 30 }, \
  { "v8", 31 }, { "v9", 32 }, { "v10", 33 }, { "v11", 34 }, \
  { "v12", 35 }, { "v13", 36 }, { "v14", 37 }, { "v15", 38 } }

/* %r15 is the base register for the default data area (__dp).  See
   ABI.md; -medda32 turns data-area addressing off entirely.  */
#define C33_DP_REGNUM 15

/* The reach of a single add/sub %sp,imm10.  The immediate is scaled by 4 and
   the two forms cannot be ext-extended (core manual p64, both extension rows
   read "Unusable"), so 1023 * 4 bytes is the most one instruction can move
   the stack pointer.  Anything larger goes through add_sp_big.  */
#define C33_MAX_SP_ADJUST (1023 * 4)

/* The callee-saved range, %r0-%r3 (ABI.md).  */
#define C33_FIRST_SAVED_REG 0
#define C33_LAST_SAVED_REG  3

/* The unwinder hands a landing pad the exception pointer and selector in
   %r4 and %r5, the return value registers, as i386 and m68k use theirs.
   They sit just above the callee-saved block, so a function that calls
   __builtin_eh_return saves %r0-%r5 with one pushn (see
   c33_saved_regs).  The stack adjustment travels in %r13,
   which the epilogue does not touch.  */
#define C33_EH_LAST_DATA_REG 5
#define EH_RETURN_DATA_REGNO(N) ((N) < 2 ? (N) + 4 : INVALID_REGNUM)
#define EH_RETURN_STACKADJ_RTX  gen_rtx_REG (Pmode, 13)

/* -mfdpic: the unwind tables are shared text, as SH's are: they reach code
   PC-relative and data relative to the module's data segment
   (DW_EH_PE_datarel, from %r15's __dp), so they hold no address the
   loader would have to relocate.  A global datum -- a type_info, or the
   personality routine's descriptor -- is reached through a word of its
   own in the data segment (DW.ref.<name>), which holds its address; for
   the personality routine that is its descriptor, as c33_assemble_integer
   writes for any function.  */
/* The C33 Linux ELF ABI's tables are PC-relative, with a global datum's
   word in the data segment, as on most PIC targets.  */
#define ASM_PREFERRED_EH_DATA_FORMAT(CODE, GLOBAL)			\
  (TARGET_FDPIC								\
   ? (((GLOBAL) ? DW_EH_PE_indirect | DW_EH_PE_datarel : DW_EH_PE_pcrel) \
      | ((CODE) ? 0 : DW_EH_PE_sdata4))					\
   : TARGET_ENTRY_DP							\
   ? (((GLOBAL) ? DW_EH_PE_indirect : 0) | DW_EH_PE_pcrel | DW_EH_PE_sdata4) \
   : DW_EH_PE_absptr)

/* dwarf2asm writes encoded pointers with .4byte itself, past
   TARGET_ASM_INTEGER: the %r15-relative ones are asked for here, as SH
   asks for its @GOTOFF.  It asks before making an indirect pointer's word,
   which it does if this declines, and asks again with the word.  */
#define ASM_MAYBE_OUTPUT_ENCODED_ADDR_RTX(FILE, ENCODING, SIZE, ADDR, DONE) \
  do									\
    {									\
      if (TARGET_FDPIC && ((ENCODING) & DW_EH_PE_indirect)		\
	  && GET_CODE (ADDR) == SYMBOL_REF && SYMBOL_REF_FUNCTION_P (ADDR)) \
	c33_note_eh_function (ADDR);					\
      if (TARGET_FDPIC && ((ENCODING) & 0x70) == DW_EH_PE_datarel	\
	  && !((ENCODING) & DW_EH_PE_indirect) && (SIZE) == 4)		\
	{								\
	  fputs ("\t.4byte\tdoff(", (FILE));				\
	  output_addr_const ((FILE), (ADDR));				\
	  fputs (")\n", (FILE));					\
	  goto DONE;							\
	}								\
    }									\
  while (0)

/* This is how to output an element of a case-vector that is absolute.  */

/* Jump tables hold absolute 4-byte addresses.

   Not 2-byte differences, which is what this was inherited doing: the EPSON
   assembler emits 0 for a .short whose value is the difference of two labels
   when the labels come *later* in the file -- which is always the case for a
   jump table, whose entries point forward at the case bodies.  The bug is in
   the original assembler too, so the 3.3.2 backend sidestepped it the same
   way, with CASE_VECTOR_MODE Pmode and .long entries.

   The binutils 2.47 port resolves forward differences, .short and .long
   alike, so -msep-data uses them (below).  Firmware keeps the absolute
   form, which is one add cheaper per dispatch and changes nothing that has
   been measured.  */

#define ASM_OUTPUT_ADDR_VEC_ELT(FILE, VALUE) \
  fprintf (FILE, "\t.long .L%d\n", VALUE)

/* -msep-data: each entry is the case's offset from the table, a link-time
   constant, so the table needs no relocation and stays in the shared text.
   Absolute entries cost every process a relocated copy in .data.rel.ro: 700
   words of BusyBox's 2,819 relocations.  casesi adds the table's address
   back.  */

#define CASE_VECTOR_PC_RELATIVE TARGET_SEP_DATA

#define ASM_OUTPUT_ADDR_DIFF_ELT(FILE, BODY, VALUE, REL) \
  fprintf (FILE, "\t.long .L%d-.L%d\n", VALUE, REL)

#define ASM_OUTPUT_ALIGN(FILE, LOG)	\
  if ((LOG) != 0)			\
    fprintf (FILE, "\t.align %d\n", (LOG))

/* Use dwarf2 debugging info by default.  */
#undef  PREFERRED_DEBUGGING_TYPE
#define PREFERRED_DEBUGGING_TYPE   DWARF2_DEBUG
#define DWARF2_DEBUGGING_INFO	   1
/* C33 gas implements DWARF .file/.loc directives, including discriminators.
   GCC's generic configure probe has no C33 instruction spelling and therefore
   cannot discover this automatically.  */
#define DWARF2_ASM_LINE_DEBUG_INFO 1
#define DWARF2_ASM_VIEW_DEBUG_INFO 1

#define DWARF2_FRAME_INFO          1
#define DWARF2_UNWIND_INFO         0
/* The return address is on the stack. Its unwind column stays at 22.
   Scalar and packed views share DWARF numbers 32 through 47.  */
#define DEBUGGER_REGNO(R) \
  (C33_FP_REGNO_P (R) ? 32 + (R) - FIRST_FP_REGNUM : (R))
#define DWARF_FRAME_REGISTERS 48
#define INCOMING_FRAME_SP_OFFSET  UNITS_PER_WORD
#define INCOMING_RETURN_ADDR_RTX   gen_rtx_MEM (Pmode, stack_pointer_rtx)
#define DWARF_FRAME_RETURN_COLUMN  22

#ifndef ASM_GENERATE_INTERNAL_LABEL
#define ASM_GENERATE_INTERNAL_LABEL(STRING, PREFIX, NUM)  \
  sprintf (STRING, "*.%s%u", PREFIX, (unsigned int)(NUM))
#endif

/* Specify the machine mode that this machine uses
   for the index in the tablejump instruction.  */
#define CASE_VECTOR_MODE Pmode

/* The switch instruction requires that the jump table immediately follow
   it.  */
#define JUMP_TABLES_IN_TEXT_SECTION (!TARGET_JUMP_TABLES_IN_DATA_SECTION)

#undef ASM_OUTPUT_BEFORE_CASE_LABEL
#define ASM_OUTPUT_BEFORE_CASE_LABEL(FILE,PREFIX,NUM,TABLE) \
  ASM_OUTPUT_ALIGN ((FILE), (TARGET_BIG_SWITCH ? 2 : 1))

#define WORD_REGISTER_OPERATIONS 1

/* Byte and short loads sign extend the value to a word.  */
#define LOAD_EXTEND_OP(MODE) SIGN_EXTEND

/* Max number of bytes we can move from memory to memory
   in one reasonably fast instruction.  */
#define MOVE_MAX	4

/* Define if shifts truncate the shift count
   which implies one can omit a sign-extension or zero-extension
   of a shift count.  */
#define SHIFT_COUNT_TRUNCATED 1

/* Specify the machine mode that pointers have.
   After generation of rtl, the compiler makes no further distinction
   between pointers and any other objects of this machine mode.  */
#define Pmode SImode

/* A function address in a call instruction
   is a byte address (for indexing purposes)
   so give the MEM rtx a byte's mode.  */
#define FUNCTION_MODE QImode

/* Tell compiler we want to support GHS pragmas */
#define REGISTER_TARGET_PRAGMAS() do {				\
  c_register_pragma ("ghs", "interrupt", ghs_pragma_interrupt);	\
  c_register_pragma ("ghs", "section",   ghs_pragma_section);	\
  c_register_pragma ("ghs", "starttda",  ghs_pragma_starttda);	\
  c_register_pragma ("ghs", "startsda",  ghs_pragma_startsda);	\
  c_register_pragma ("ghs", "startzda",  ghs_pragma_startzda);	\
  c_register_pragma ("ghs", "endtda",    ghs_pragma_endtda);	\
  c_register_pragma ("ghs", "endsda",    ghs_pragma_endsda);	\
  c_register_pragma ("ghs", "endzda",    ghs_pragma_endzda);	\
} while (0)

/* enum GHS_SECTION_KIND is an enumeration of the kinds of sections that
   can appear in the "ghs section" pragma.  These names are used to index
   into the GHS_default_section_names[] and GHS_current_section_names[]
   that are defined in c33.cc, and so the ordering of each must remain
   consistent.

   These arrays give the default and current names for each kind of
   section defined by the GHS pragmas.  The current names can be changed
   by the "ghs section" pragma.  If the current names are null, use
   the default names.  Note that the two arrays have different types.

   For the *normal* section kinds (like .data, .text, etc.) we do not
   want to explicitly force the name of these sections, but would rather
   let the linker (or at least the back end) choose the name of the
   section, UNLESS the user has forced a specific name for these section
   kinds.  To accomplish this set the name in ghs_default_section_names
   to null.  */

enum GHS_section_kind
{
  GHS_SECTION_KIND_DEFAULT,

  GHS_SECTION_KIND_TEXT,
  GHS_SECTION_KIND_DATA,
  GHS_SECTION_KIND_RODATA,
  GHS_SECTION_KIND_BSS,
  GHS_SECTION_KIND_SDATA,
  GHS_SECTION_KIND_ROSDATA,
  GHS_SECTION_KIND_TDATA,
  GHS_SECTION_KIND_ZDATA,
  GHS_SECTION_KIND_ROZDATA,

  COUNT_OF_GHS_SECTION_KINDS  /* must be last */
};

/* The following code is for handling pragmas supported by the
   c33 compiler produced by Green Hills Software.  This is at
   the specific request of a customer.  */

typedef struct data_area_stack_element
{
  struct data_area_stack_element * prev;
  c33_data_area                   data_area; /* Current default data area.  */
} data_area_stack_element;

/* Track the current data area set by the
   data area pragma (which can be nested).  */
extern data_area_stack_element * data_area_stack;

/* Names of the various data areas used on the c33.  */
extern const char * GHS_default_section_names [(int) COUNT_OF_GHS_SECTION_KINDS];
extern const char * GHS_current_section_names [(int) COUNT_OF_GHS_SECTION_KINDS];

/* The assembler op to start the file.  */

#define FILE_ASM_OP "\t.file\n"

/* Implement ZDA, TDA, and SDA */


#define SYMBOL_FLAG_ZDA		(SYMBOL_FLAG_MACH_DEP << 0)
#define SYMBOL_FLAG_TDA		(SYMBOL_FLAG_MACH_DEP << 1)
#define SYMBOL_FLAG_SDA		(SYMBOL_FLAG_MACH_DEP << 2)
#define SYMBOL_REF_ZDA_P(X)	((SYMBOL_REF_FLAGS (X) & SYMBOL_FLAG_ZDA) != 0)
#define SYMBOL_REF_TDA_P(X)	((SYMBOL_REF_FLAGS (X) & SYMBOL_FLAG_TDA) != 0)
#define SYMBOL_REF_SDA_P(X)	((SYMBOL_REF_FLAGS (X) & SYMBOL_FLAG_SDA) != 0)

#define TARGET_ASM_INIT_SECTIONS c33_asm_init_sections

#define ADJUST_INSN_LENGTH(INSN, LENGTH) \
  ((LENGTH) = c33_adjust_insn_length ((INSN), (LENGTH)))

#endif /* ! GCC_C33_H */
