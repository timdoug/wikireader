/* Subroutines for insn-output.cc for the Seiko Epson C33
   Copyright (C) 1996-2026 Free Software Foundation, Inc.
   Contributed by Jeff Law (law@cygnus.com).

   This file is part of GCC.

   GCC is free software; you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3, or (at your option)
   any later version.

   GCC is distributed in the hope that it will be useful, but WITHOUT
   ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
   FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
   for more details.

   You should have received a copy of the GNU General Public License
   along with GCC; see the file COPYING3.  If not see
   <http://www.gnu.org/licenses/>.  */

#define IN_TARGET_CODE 1

#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "backend.h"
#include "target.h"
#include "rtl.h"
#include "tree.h"
#include "df.h"
#include "memmodel.h"
#include "tm_p.h"
#include "stringpool.h"
#include "attribs.h"
#include "insn-config.h"
#include "optabs.h"
#include "regs.h"
#include "emit-rtl.h"
#include "recog.h"
#include "diagnostic-core.h"
#include "stor-layout.h"
#include "varasm.h"
#include "calls.h"
#include "conditions.h"
#include "output.h"
#include "insn-attr.h"
#include "explow.h"
#include "expmed.h"
#include "expr.h"
#include "cfgrtl.h"
#include "builtins.h"
#include "rtl-iter.h"
#include "opts.h"
#include "predict.h"
#if C33_NATIVE_TLS
#include "c33-linux-tls.h"
#endif

/* This file should be included last.  */
#include "target-def.h"

#ifndef streq
#define streq(a,b) (strcmp (a, b) == 0)
#endif

static void c33_print_operand_address (FILE *, machine_mode, rtx);

const char *
c33_output_thread_pointer (rtx *operands)
{
#if C33_NATIVE_TLS
  /* The extended core holds the thread pointer in %tp, which is readable
     in user mode.  */
  if (TARGET_C33_MMU)
    return "ld.w %0,%%tp";
  rtx address_operands[2] = { operands[0], GEN_INT (C33_TLS_SLOT_ADDRESS) };
  output_asm_insn ("xld.w %0,%1", address_operands);
  return "ld.w %0,[%0]";
#else
  gcc_unreachable ();
#endif
}

/* Names of the various data areas used on the c33.  */
const char * GHS_default_section_names [(int) COUNT_OF_GHS_SECTION_KINDS];
const char * GHS_current_section_names [(int) COUNT_OF_GHS_SECTION_KINDS];

/* Track the current data area set by the data area pragma (which
   can be nested).  Tested by check_default_data_area.  */
data_area_stack_element * data_area_stack = NULL;

/* True if we don't need to check any more if the current
   function is an interrupt handler.  */
static int c33_interrupt_cache_p = FALSE;

/* Whether current function is an interrupt handler.  */
static int c33_interrupt_p = FALSE;

static GTY(()) section * rosdata_section;
static GTY(()) section * rozdata_section;
static GTY(()) section * tdata_section;
static GTY(()) section * zdata_section;
static GTY(()) section * zbss_section;

/* We use this to wrap all emitted insns in the prologue.  */
static rtx
F (rtx x)
{
  if (GET_CODE (x) != CLOBBER)
    RTX_FRAME_RELATED_P (x) = 1;
  return x;
}

/* Mark all the subexpressions of the PARALLEL rtx PAR as
   frame-related.  Return PAR.

   dwarf2out.cc:dwarf2out_frame_debug_expr ignores sub-expressions of a
   PARALLEL rtx other than the first if they do not have the
   FRAME_RELATED flag set on them.  */

static rtx
c33_all_frame_related (rtx par)
{
  int len = XVECLEN (par, 0);
  int i;

  gcc_assert (GET_CODE (par) == PARALLEL);
  for (i = 0; i < len; i++)
    F (XVECEXP (par, 0, i));

  return par;
}

/* Handle the TARGET_PASS_BY_REFERENCE target hook.
   Specify whether to pass the argument by reference.  */

static bool
c33_pass_by_reference (cumulative_args_t, const function_arg_info &arg)
{
  /* Nothing 3.3.2 knew is passed by reference.  gcc 3.3.2 has no
     pass-by-reference hook at all: its FUNCTION_ARG returns 0 for BLKmode,
     which copies the aggregate onto the stack *by value*.  Passing a hidden
     pointer instead is a silent ABI break against every prebuilt object in
     ROOT_IMAGE.

     A quad (TFmode, _Float128), which 3.3.2 did not have, is passed by
     reference.  By value its second operand would go on the stack, and a
     library call's stack argument is not safe here: the const libcalls
     computing the other operand store their own arguments in the same
     outgoing area, which the register allocator can make the operand's
     home.

     A complex quad (TCmode) is passed by reference too. By value the
     eight words of the argument would start at an argument register and
     run into %r13 and %r14, the scratch registers of the .plt entries and
     the __dp prologue of the C33 Linux ABI.  */
  return arg.mode == TFmode || arg.mode == TCmode;
}

/* Whether an argument or result of MODE and TYPE is an aggregate in memory.
   One with less than the alignment of a scalar mode of the same size is in
   memory for every core.  With STRICT_ALIGNMENT such a type has BLKmode,
   without it the scalar mode.  */

static bool
c33_memory_aggregate_p (machine_mode mode, const_tree type)
{
  return mode == BLKmode
	 || (type && AGGREGATE_TYPE_P (type)
	     && TYPE_ALIGN (type) < GET_MODE_ALIGNMENT (mode));
}

/* Scalar FP arguments and results, including records assigned these
   machine modes, use a separate register bank on C33ext.  */
static bool
c33_fp_argument_p (machine_mode mode)
{
  return TARGET_C33_MMU && (mode == SFmode || mode == DFmode);
}

/* Return an RTX to represent where argument ARG will be passed to a function.
   If the result is NULL_RTX, the argument will be pushed.  */

static rtx
c33_function_arg (cumulative_args_t cum_v, const function_arg_info &arg)
{
  CUMULATIVE_ARGS *cum = get_cumulative_args (cum_v);
  int size, align;

  if (arg.end_marker_p ())
    return NULL_RTX;

  /* An aggregate with no scalar mode is copied onto the stack by value and
     consumes no argument register -- scalars and aggregates are independent
     streams, so h1(u32 a, struct S12 s, u32 b) puts b in %r7, not %r8.
     Return before touching nbytes; see c33_function_arg_advance.  */
  if (!arg.named || c33_memory_aggregate_p (arg.mode, arg.type))
    return NULL_RTX;

  if (c33_fp_argument_p (arg.mode))
    return cum->fp_slots < C33_FP_ARG_REGS
	   ? gen_rtx_REG (arg.mode, FIRST_FP_REGNUM + cum->fp_slots)
	   : NULL_RTX;

  size = GET_MODE_SIZE (arg.mode);

  /* VOIDmode: the end-of-arguments marker.  Must not disturb nbytes.  */
  if (size < 1)
    return NULL_RTX;

  /* BIGGEST_ALIGNMENT is 32, so only vectors and records with an aligned
     attribute or an _Atomic member have a TYPE_ALIGN of more than a word.
     For every other type this rounding is a no-op -- which is exactly why
     an 8-byte scalar starts at the next free word rather than the next free
     *even* word.  Deriving the alignment from the size instead (as V850
     does) is what put a long long in %r8:%r9 where 3.3.2 uses %r7:%r8.  */
  if (arg.type)
    align = TYPE_ALIGN (arg.type) / BITS_PER_UNIT;
  else
    /* A library call has only the mode, but its callee in libgcc is C with
       types, whose alignment never exceeds a word: place the argument as
       that callee expects it.  Aligned by its size, the first quad operand
       of __addtf3 (after the hidden return pointer) would go on the stack,
       while libgcc reads it from %r7-%r10.  */
    align = MIN (size, BIGGEST_ALIGNMENT / BITS_PER_UNIT);

  cum->nbytes = (cum->nbytes + align - 1) &~(align - 1);

  if (cum->nbytes >= 4 * UNITS_PER_WORD)
    return NULL_RTX;

  /* On classic C33 the two 8-byte scalar modes disagree.  A double that would
     start in the last slot goes wholly on the stack and consumes nothing, so
     the next argument still gets %r9.  A long long in the same position is
     passed in %r9:%r10 -- one register past the documented argument set.
     Both are 3.3.2's behaviour, verified from its callee side.  */
  if (arg.mode == DFmode && cum->nbytes >= 3 * UNITS_PER_WORD)
    return NULL_RTX;

  return gen_rtx_REG (arg.mode, 6 + cum->nbytes / UNITS_PER_WORD);
}

/* Return the number of bytes which must be put into registers
   for values which are part in registers and part in memory.  */
static int
c33_arg_partial_bytes (cumulative_args_t, const function_arg_info &)
{
  /* No argument is ever split between registers and the stack.  gcc 3.3.2
     does not define FUNCTION_ARG_PARTIAL_NREGS at all, so an argument is
     either wholly in registers or wholly in memory, and c33_function_arg
     alone decides which.  The previous version of this hook computed its own
     answer and contradicted c33_function_arg for an 8-byte scalar in the
     last slot -- function_arg handed back a full register pair while this
     said only four bytes were in registers.  Nothing caught it because the
     bogus size-derived alignment meant no 8-byte argument could land
     there.  */
  return 0;
}

/* Update the data in CUM to advance over argument ARG.  */

static void
c33_function_arg_advance (cumulative_args_t cum_v,
			   const function_arg_info &arg)
{
  CUMULATIVE_ARGS *cum = get_cumulative_args (cum_v);

  if (arg.end_marker_p ())
    return;

  /* Skip stack-only arguments before advancing either cursor.  */
  if (!arg.named || c33_memory_aggregate_p (arg.mode, arg.type))
    return;

  if (c33_fp_argument_p (arg.mode))
    {
      ++cum->fp_slots;
      return;
    }

  if (arg.mode == DFmode && cum->nbytes >= 3 * UNITS_PER_WORD)
    return;

  cum->nbytes += ((GET_MODE_SIZE (arg.mode) + UNITS_PER_WORD - 1)
		  & -UNITS_PER_WORD);
}

/* __builtin_apply's call: every register that can hold a result is saved
   in RESULT_VECTOR.  It forwards a prototyped call's arguments; a variadic
   one's anonymous arguments are on the stack, where a typed destination
   does not look for them.  */

void
c33_expand_untyped_call (rtx function, rtx result_vector)
{
  int i;

  emit_call_insn (gen_call (function, const0_rtx));

  for (i = 0; i < XVECLEN (result_vector, 0); ++i)
    {
      rtx set = XVECEXP (result_vector, 0, i);
      emit_move_insn (SET_DEST (set), SET_SRC (set));
    }

  emit_insn (gen_blockage ());
}

/* Return the high and low words of a CONST_DOUBLE */

static void
const_double_split (rtx x, HOST_WIDE_INT * p_high, HOST_WIDE_INT * p_low)
{
  if (GET_CODE (x) == CONST_DOUBLE)
    {
      long t[2];

      switch (GET_MODE (x))
	{
	case E_DFmode:
	  REAL_VALUE_TO_TARGET_DOUBLE (*CONST_DOUBLE_REAL_VALUE (x), t);
	  *p_high = t[1];	/* since c33 is little endian */
	  *p_low = t[0];	/* high is second word */
	  return;

	case E_SFmode:
	  REAL_VALUE_TO_TARGET_SINGLE (*CONST_DOUBLE_REAL_VALUE (x), *p_high);
	  *p_low = 0;
	  return;

	case E_VOIDmode:
	case E_DImode:
	  *p_high = CONST_DOUBLE_HIGH (x);
	  *p_low  = CONST_DOUBLE_LOW (x);
	  return;

	default:
	  break;
	}
    }

  fatal_insn ("const_double_split got a bad insn:", x);
}


/* Return the cost of the rtx R with code CODE.  */

static int
const_costs_int (HOST_WIDE_INT value, int zero_cost)
{
  if (CONST_OK_FOR_I (value))
      return zero_cost;
  else if (CONST_OK_FOR_J (value))
    return 1;
  else if (CONST_OK_FOR_K (value))
    return 2;
  else
    return 4;
}

static int
const_costs (rtx r, enum rtx_code c)
{
  HOST_WIDE_INT high, low;

  switch (c)
    {
    case CONST_INT:
      return const_costs_int (INTVAL (r), 0);

    case CONST_DOUBLE:
      /* A quad (TFmode) constant is moved a word at a time, never split
	 here: priced as four words that need their ext.  */
      if (GET_MODE_SIZE (GET_MODE (r)) > 8)
	return 4 * const_costs_int (-1, 1);
      const_double_split (r, &high, &low);
      if (GET_MODE (r) == SFmode)
	return const_costs_int (high, 1);
      else
	return const_costs_int (high, 1) + const_costs_int (low, 1);

    case SYMBOL_REF:
    case LABEL_REF:
    case CONST:
      return 2;

    case HIGH:
      return 1;

    default:
      return 4;
    }
}

static bool
c33_rtx_costs (rtx x, machine_mode mode, int outer_code,
		int opno ATTRIBUTE_UNUSED, int *total, bool speed)
{
  enum rtx_code code = GET_CODE (x);

  /* The FPU of the extended core, in clocks.  */
  if (TARGET_C33_MMU && speed)
    {
      bool wide = mode == DFmode;
      int clocks = 0;

      switch (code)
	{
	case PLUS:
	case MINUS:
	  clocks = wide ? 10 : mode == SFmode ? 8 : 0;
	  break;
	case MULT:
	  clocks = wide ? 12 : mode == SFmode ? 7 : 0;
	  break;
	case DIV:
	  clocks = wide ? 35 : mode == SFmode ? 19 : 0;
	  break;
	case FLOAT:
	case UNSIGNED_FLOAT:
	  clocks = wide ? 8 : mode == SFmode ? 6 : 0;
	  break;
	case FIX:
	case UNSIGNED_FIX:
	case FLOAT_EXTEND:
	case FLOAT_TRUNCATE:
	  if (mode == SImode || wide || mode == SFmode)
	    clocks = 6;
	  break;
	default:
	  break;
	}
      if (clocks)
	{
	  /* The operands are registers, or are priced on their own.  */
	  *total = COSTS_N_INSNS (clocks);
	  return false;
	}
    }

  switch (code)
    {
    case CONST_INT:
    case CONST_DOUBLE:
    case CONST:
    case SYMBOL_REF:
    case LABEL_REF:
      *total = COSTS_N_INSNS (const_costs (x, code));
      return true;

    case UMOD:
    case UDIV:
      if (TARGET_C33_MMU && mode == SImode)
	{
	  /* divremu.w takes one word and up to 36 clocks including
	     alignment and writeback.  The remainder needs a move.  */
	  *total = COSTS_N_INSNS ((speed ? 36 : 1) + (code == UMOD));
	  return false;
	}
      /* FALLTHRU */
    case MOD:
    case DIV:
      /* Other word divides call a helper.  Let expmed trade the call
         for a multiply and shifts for constant divisors.  */
      if (speed && mode == SImode)
	*total = COSTS_N_INSNS (64);
      else if (TARGET_C33E && !speed)
        *total = 6;
      else
	*total = 60;
      return true;

    case MULT:
      if (TARGET_C33E
	  && (mode == SImode || mode == HImode || mode == QImode))
        {
	  if (GET_CODE (XEXP (x, 1)) == REG)
	    *total = 4;
	  else if (GET_CODE (XEXP (x, 1)) == CONST_INT)
	    {
	      if (CONST_OK_FOR_O (INTVAL (XEXP (x, 1))))
	        *total = 6;
	      else if (CONST_OK_FOR_K (INTVAL (XEXP (x, 1))))
	        *total = 10;
	    }
        }
      else
	*total = 20;
      return true;

    case ZERO_EXTRACT:
      if (outer_code == COMPARE)
	*total = 0;
      return false;

    default:
      return false;
    }
}

/* Print operand X using operand code CODE to assembly language output file
   FILE.  */

static void
c33_print_operand (FILE * file, rtx x, int code)
{
  HOST_WIDE_INT high, low;

  switch (code)
    {
    case 's':
    case 'v':
      gcc_assert (c33_fp_reg_p (x));
      fprintf (file, "%%%c%u", code, REGNO (x) - FIRST_FP_REGNUM);
      break;

    case '#':
      /* The ".d" that turns a branch or call into its delayed form.  Printed
	 only when the delay-slot pass actually found something to put in the
	 slot; an unfilled branch must stay undelayed, because the slot is
	 not annulled and whatever follows would be executed either way.  */
      if (dbr_sequence_length () != 0)
	fputs (".d", file);
      return;

    case 'c':
      /* We use 'c' operands with symbols for .vtinherit.  */
      if (GET_CODE (x) == SYMBOL_REF)
        {
          output_addr_const(file, x);
          break;
        }
      /* Fall through.  */
    case 'b':
    case 'B':
    case 'C':
    case 'd':
    case 'D':
      /* The condition suffix of a jr<cc> / sjr<cc> / xjr<cc> branch.  Upper
	 case reverses the condition.  The C33 has no branch on the sign bit
	 alone, which is why c33_select_cc_mode restricts CCNZmode to EQ and
	 NE -- there is nothing for 'd'/'D' to do that 'b'/'B' does not.  */
      if (GET_MODE (XEXP (x, 0)) == CCFPmode)
	{
	  /* fcmp leaves C, V, Z and N as 1001 for less, 0010 for equal,
	     0000 for greater and 1000 for unordered.  */
	  enum rtx_code cond = GET_CODE (x);

	  if (code == 'B' || code == 'C' || code == 'D')
	    cond = reverse_condition_maybe_unordered (cond);
	  switch (cond)
	    {
	    case EQ:   fputs ("eq",  file); break;
	    case NE:   fputs ("ne",  file); break;
	    case LT:   fputs ("lt",  file); break;
	    case LE:   fputs ("le",  file); break;
	    case GT:   fputs ("ugt", file); break;
	    case GE:   fputs ("uge", file); break;
	    case UNLT: fputs ("ult", file); break;
	    case UNLE: fputs ("ule", file); break;
	    case UNGT: fputs ("gt",  file); break;
	    case UNGE: fputs ("ge",  file); break;
	    default:
	      gcc_unreachable ();
	    }
	  break;
	}
      switch ((code == 'B' || code == 'C' || code == 'D')
	      ? reverse_condition (GET_CODE (x)) : GET_CODE (x))
	{
	  case EQ:  fputs ("eq",  file); break;
	  case NE:  fputs ("ne",  file); break;
	  case GT:  fputs ("gt",  file); break;
	  case GE:  fputs ("ge",  file); break;
	  case LT:  fputs ("lt",  file); break;
	  case LE:  fputs ("le",  file); break;
	  case GTU: fputs ("ugt", file); break;
	  case GEU: fputs ("uge", file); break;
	  case LTU: fputs ("ult", file); break;
	  case LEU: fputs ("ule", file); break;
	  default:
	    gcc_unreachable ();
	}
      break;
    case 'p':
      /* The ext prefix pair carrying a default-data-area displacement, with
	 the tab that starts the instruction it prefixes.  X is either the
	 symbolic address itself or the MEM holding one.  */
      {
	rtx addr = MEM_P (x) ? XEXP (x, 0) : x;

	fputs ("ext doff_hi(", file);
	output_addr_const (file, addr);
	fputs (")\n\text doff_lo(", file);
	output_addr_const (file, addr);
	fputs (")\n\t", file);
      }
      break;

    case 'F':			/* High word of CONST_DOUBLE.  */
      switch (GET_CODE (x))
	{
	case CONST_INT:
	  fprintf (file, "%d", (INTVAL (x) >= 0) ? 0 : -1);
	  break;

	case CONST_DOUBLE:
	  const_double_split (x, &high, &low);
	  fprintf (file, "%ld", (long) high);
	  break;

	default:
	  gcc_unreachable ();
	}
      break;
    case 'G':			/* Low word of CONST_DOUBLE.  */
      switch (GET_CODE (x))
	{
	case CONST_INT:
	  fprintf (file, "%ld", (long) INTVAL (x));
	  break;

	case CONST_DOUBLE:
	  const_double_split (x, &high, &low);
	  fprintf (file, "%ld", (long) low);
	  break;

	default:
	  gcc_unreachable ();
	}
      break;
    case 'L':
      fprintf (file, "%d\n", (int)(INTVAL (x) & 0xffff));
      break;
    case 'M':
      fprintf (file, "%d", exact_log2 (INTVAL (x)));
      break;
    case 'O':
      gcc_assert (special_symbolref_operand (x, VOIDmode));

      if (GET_CODE (x) == CONST)
	x = XEXP (XEXP (x, 0), 0);
      else
	gcc_assert (GET_CODE (x) == SYMBOL_REF);

      if (SYMBOL_REF_ZDA_P (x))
	fprintf (file, "zdaoff");
      else if (SYMBOL_REF_SDA_P (x))
	fprintf (file, "sdaoff");
      else if (SYMBOL_REF_TDA_P (x))
	fprintf (file, "tdaoff");
      else
	gcc_unreachable ();
      break;
    case 'P':
      gcc_assert (special_symbolref_operand (x, VOIDmode));
      output_addr_const (file, x);
      break;
    case 'Q':
      gcc_assert (special_symbolref_operand (x, VOIDmode));

      if (GET_CODE (x) == CONST)
	x = XEXP (XEXP (x, 0), 0);
      else
	gcc_assert (GET_CODE (x) == SYMBOL_REF);

      if (SYMBOL_REF_ZDA_P (x))
	fprintf (file, "r0");
      else if (SYMBOL_REF_SDA_P (x))
	fprintf (file, "gp");
      else if (SYMBOL_REF_TDA_P (x))
	fprintf (file, "ep");
      else
	gcc_unreachable ();
      break;
    case 'R':		/* 2nd word of a double.  */
      switch (GET_CODE (x))
	{
	case REG:
	  fputs (reg_names[REGNO (x) + 1], file);
	  break;
	case MEM:
	  {
	    machine_mode mode = GET_MODE (x);
	    x = XEXP (adjust_address (x, SImode, 4), 0);
	    c33_print_operand_address (file, mode, x);
	    if (GET_CODE (x) == CONST_INT)
	      fprintf (file, "[r0]");
	  }
	  break;

	case CONST_INT:
	  {
	    unsigned HOST_WIDE_INT v = INTVAL (x);

	    /* Trickery to avoid problems with shifting
	       32-bits at a time on a 32-bit host.  */
	    v = v >> 16;
	    v = v >> 16;
	    fprintf (file, HOST_WIDE_INT_PRINT_HEX, v);
	    break;
	  }

	case CONST_DOUBLE:
	  fprintf (file, HOST_WIDE_INT_PRINT_HEX, CONST_DOUBLE_HIGH (x));
	  break;

	default:
	  debug_rtx (x);
	  gcc_unreachable ();
	}
      break;
    case 'W':			/* Print the instruction suffix.  */
      switch (GET_MODE (x))
	{
	default:
	  gcc_unreachable ();

	case E_QImode: fputs (".b", file); break;
	case E_HImode: fputs (".h", file); break;
	case E_SImode: fputs (".w", file); break;
	case E_SFmode: fputs (".w", file); break;
	}
      break;
    case '.':			/* Register r0.  */
      fputs (reg_names[0], file);
      break;
    case 'z':			/* Reg or zero.  */
      if (REG_P (x))
	fputs (reg_names[REGNO (x)], file);
      else if ((GET_MODE(x) == SImode
		|| GET_MODE(x) == DFmode
		|| GET_MODE(x) == SFmode)
		&& x == CONST0_RTX(GET_MODE(x)))
      fputs (reg_names[0], file);
      else
	{
	  gcc_assert (x == const0_rtx);
	  fputs (reg_names[0], file);
	}
      break;
    default:
      switch (GET_CODE (x))
	{
	case MEM:
	  /* c33_legitimate_address_p turns these away; see there.  */
	  if (CONST_INT_P (XEXP (x, 0)))
	    output_operand_lossage ("no C33 addressing mode for the absolute "
				    "address %wd", INTVAL (XEXP (x, 0)));
	  else
	    output_address (GET_MODE (x), XEXP (x, 0));
	  break;

	case REG:
	  if (c33_fp_reg_p (x) && GET_MODE (x) == SFmode)
	    c33_print_operand (file, x, 's');
	  else
	    fputs (reg_names[REGNO (x)], file);
	  break;
	case SUBREG:
	  fputs (reg_names[subreg_regno (x)], file);
	  break;
	case CONST_DOUBLE:
	  fprintf (file, HOST_WIDE_INT_PRINT_HEX, CONST_DOUBLE_LOW (x));
	  break;

	case CONST_INT:
	case SYMBOL_REF:
	case CONST:
	case LABEL_REF:
	case CODE_LABEL:
	  c33_print_operand_address (file, VOIDmode, x);
	  break;
	default:
	  gcc_unreachable ();
	}
      break;

    }
}


/* Output assembly language output for the address ADDR to FILE.  */

static void
c33_print_operand_address (FILE * file, machine_mode /*mode*/, rtx addr)
{
  /* Addresses print *without* the surrounding brackets: every template that
     uses one writes them itself, as "ld.w %0,[%1]".  That is also how the
     3.3.2 backend did it.  The forms are [%rb], [%rb]+ and [%rb+disp]
     (core manual 5.5); the assembler supplies whatever ext prefixes the
     displacement needs.  */

  switch (GET_CODE (addr))
    {
    case REG:
    case SUBREG:
      c33_print_operand (file, addr, 0);
      break;

    case POST_INC:
      /* The trailing "+" belongs to the template, which writes "[%1]+".  */
      c33_print_operand (file, XEXP (addr, 0), 0);
      break;

    case PLUS:
      {
	rtx base = XEXP (addr, 0);
	rtx off = XEXP (addr, 1);

	/* Canonical form is (plus reg disp), but accept the reverse.  */
	if (CONST_INT_P (base))
	  std::swap (base, off);

	c33_print_operand (file, base, 0);
	if (!CONST_INT_P (off) || INTVAL (off) >= 0)
	  fprintf (file, "+");
	c33_print_operand (file, off, 0);
      }
      break;

    default:
      output_addr_const (file, addr);
      break;
    }
}

static bool
c33_print_operand_punct_valid_p (unsigned char code)
{
  return code == '.' || code == '#';
}

/* When assemble_integer is used to emit the offsets for a switch
   table it can encounter (TRUNCATE:HI (MINUS:SI (LABEL_REF:SI) (LABEL_REF:SI))).
   output_addr_const will normally barf at this, but it is OK to omit
   the truncate and just emit the difference of the two labels.  The
   .hword directive will automatically handle the truncation for us.

   Returns true if rtx was handled, false otherwise.  */

static bool
c33_output_addr_const_extra (FILE * file, rtx x)
{
  if (GET_CODE (x) != TRUNCATE)
    return false;

  x = XEXP (x, 0);

  /* We must also handle the case where the switch table was passed a
     constant value and so has been collapsed.  In this case the first
     label will have been deleted.  In such a case it is OK to emit
     nothing, since the table will not be used.
     (cf gcc.c-torture/compile/990801-1.c).  */
  if (GET_CODE (x) == MINUS
      && GET_CODE (XEXP (x, 0)) == LABEL_REF)
    {
      rtx_code_label *label
	= dyn_cast<rtx_code_label *> (XEXP (XEXP (x, 0), 0));
      if (label && label->deleted ())
	return true;
    }

  output_addr_const (file, x);
  return true;
}

/* reorg redirects a branch to the target of the jump it leads to, and
   marks the result crossing only if the branch already was. A branch
   carried through a jump into the other partition would keep the short
   form, which is out of range there. reorg also inverts a branch around a
   jump and deletes the jump: the old target of the branch becomes the
   fall through, which leaves a partition without a jump when the branch
   crossed. Neither is done for a crossing jump.  */

static bool
c33_can_follow_jump (const rtx_insn *follower, const rtx_insn *followee)
{
  return !CROSSING_JUMP_P (followee) && !CROSSING_JUMP_P (follower);
}

/* -msep-data promises text with no absolute addresses in it, and
   c33_legitimate_constant_p and c33_legitimate_address_p keep symbols out
   of the forms below.  Anything that slips past them is a compiler bug;
   stop here rather than emit a relocation the program loader cannot
   honour in shared text.  */

static void
c33_check_sep_data (rtx x, rtx operand)
{
  if (TARGET_SEP_DATA && c33_symbolic_p (x))
    fatal_insn ("absolute address under -msep-data:", operand);
}

/* Each C33 indirect load or store can also advance its base register
   by the size of the access.  Select uniform pieces that respect both
   alignments, or words on the extended core.  Keep mixed widths and the smallest transfers on GCC's
   normal by-pieces path.  */
static unsigned int
c33_copy_step (unsigned HOST_WIDE_INT size, unsigned int align)
{
  unsigned int step = !STRICT_ALIGNMENT || align >= 4 ? 4 : align >= 2 ? 2 : 1;
  if (size % step != 0 || size < 3 * step || size > 8 * step)
    return 0;
  return step;
}

/* Copy a tail with one more word that overlaps the one before.  */
static bool
c33_overlap_op_by_pieces_p (void)
{
  return !STRICT_ALIGNMENT;
}

static bool
c33_use_by_pieces_infrastructure_p (unsigned HOST_WIDE_INT size,
				    unsigned int align,
				    enum by_pieces_operation op, bool speed_p)
{
  if (op == MOVE_BY_PIECES && optimize && !optimize_debug
      && c33_copy_step (size, align / BITS_PER_UNIT))
    return false;
  return default_use_by_pieces_infrastructure_p (size, align, op, speed_p);
}

/* Make the update of the temporary base an explicit SET.  An early
   POST_INC can lose the distinction between this cursor and a pointer
   that remains live in the caller, e.g. across loop iterations.  */
static void
c33_block_piece (rtx mem, rtx base, rtx data, unsigned int offset,
		 bool load, bool advance)
{
  machine_mode mode = GET_MODE (data);
  mem = adjust_automodify_address (mem, mode, base, offset);
  rtx dst = load ? data : mem;
  rtx src = load ? mem : data;
  if (!advance)
    {
      emit_move_insn (dst, src);
      return;
    }
  rtx next = plus_constant (Pmode, base, GET_MODE_SIZE (mode));
  emit_insn (gen_rtx_PARALLEL (VOIDmode,
			       gen_rtvec (2, gen_rtx_SET (dst, src),
					  gen_rtx_SET (base, next))));
}

/* Expand cpymemsi.  Interleave pairs of loads with pairs of stores to
   hide load-use delays without keeping many data registers live.  */
bool
c33_expand_cpymem (rtx *ops)
{
  rtx dst = ops[0], src = ops[1];
  if (!CONST_INT_P (ops[2]) || side_effects_p (dst) || side_effects_p (src))
    return false;

  unsigned int step = c33_copy_step (UINTVAL (ops[2]), UINTVAL (ops[3]));
  if (!step)
    return false;
  unsigned int count = UINTVAL (ops[2]) / step;
  /* At six pieces the inline copy can exceed the call sequence.
     Keep the original five-piece bound when optimizing for size.  */
  if (count > 5 && !optimize_insn_for_speed_p ())
    return false;
  machine_mode mode = step == 4 ? SImode : step == 2 ? HImode : QImode;
  rtx d = copy_to_mode_reg (Pmode, XEXP (dst, 0));
  rtx s = copy_to_mode_reg (Pmode, XEXP (src, 0));
  for (unsigned int i = 0; i < count; i += 2)
    {
      rtx tmp[2];
      unsigned int group = MIN (count - i, 2);
      for (unsigned int k = 0; k < group; ++k)
	{
	  tmp[k] = gen_reg_rtx (mode);
	  c33_block_piece (src, s, tmp[k], (i + k) * step, true,
			   i + k + 1 < count);
	}
      for (unsigned int k = 0; k < group; ++k)
	c33_block_piece (dst, d, tmp[k], (i + k) * step, false,
			 i + k + 1 < count);
    }
  return true;
}

/* Return appropriate code to load up a 1, 2, or 4 integer/floating
   point value.  */

const char *
output_move_single (rtx * operands)
{
  rtx dst = operands[0];
  rtx src = operands[1];

  /* The C33 has one move instruction, ld, in a size suffixed form: ld.w,
     ld.h, ld.b and the unsigned ld.uh/ld.ub (core manual 5.5).  Destination
     comes first, so a register copy is "ld.w %rd,%rs" -- the reverse of the
     V850's "mov %rs,%rd".

     The x-prefixed spelling (xld.w) tells the assembler it may emit ext
     prefixes, which is how a 32-bit immediate or a displaced address is
     reached.  We use it wherever the operand is not provably short; the
     assembler picks the narrowest encoding that works.  */

  if (REG_P (dst))
    {
      if (REG_P (src))
	return "ld%W0\t%0,%1";

      if (CONST_INT_P (src))
	return "xld.w\t%0,%1";

      if (GET_CODE (src) == CONST_DOUBLE && GET_MODE (src) == SFmode)
	return "xld.w\t%0,%F1";

      if (MEM_P (src))
	{
	  rtx addr = XEXP (src, 0);

	  if (GET_CODE (addr) == POST_INC)
	    return "ld%W1\t%0,[%1]+";
	  if (REG_P (addr) || SUBREG_P (addr))
	    return "ld%W1\t%0,[%1]";
	  if (c33_dp_relative_address_p (addr))
	    return "%p1ld%W1\t%0,[%%r15]";
	  /* base+displacement, or an absolute address.  */
	  c33_check_sep_data (addr, src);
	  return "xld%W1\t%0,[%1]";
	}

      if (GET_CODE (src) == LABEL_REF
	  || GET_CODE (src) == SYMBOL_REF
	  || GET_CODE (src) == CONST)
	{
	  /* Taking the address of a symbol.

	     This deliberately does not use the data area, even under
	     -mno-edda32.  Materialising %r15 + doff(sym) needs
	     "ext hi; ext lo; add %rd,%r15", and add writes the condition
	     flags -- while this is a move pattern, which GCC is entitled to
	     schedule between a compare and the branch that reads it.  It
	     did exactly that in grifo's application loader:

	         cmp  %r4,0        ; test ELF32_load's result
	         ext  ...          ; address of a global
	         add  %r5,%r15     ; ...which overwrites the flags
	         jrne .L29         ; branches on the add

	     so a successful load was reported as "ELF32_load error=0" and
	     the kernel never started an application.

	     The absolute form costs nothing to use instead: both are two
	     ext prefixes and a two-byte instruction, six bytes either way.
	     Loads and stores are unaffected and still go through the data
	     area -- ld/st do not touch the flags.  */
	  c33_check_sep_data (src, src);
	  return "xld.w\t%0,%1";
	}
    }
  else if (MEM_P (dst))
    {
      rtx addr = XEXP (dst, 0);

      if (REG_P (src))
	{
	  if (GET_CODE (addr) == POST_INC)
	    return "ld%W0\t[%0]+,%1";
	  if (REG_P (addr) || SUBREG_P (addr))
	    return "ld%W0\t[%0],%1";
	  if (c33_dp_relative_address_p (addr))
	    return "%p0ld%W0\t[%%r15],%1";
	  c33_check_sep_data (addr, dst);
	  return "xld%W0\t[%0],%1";
	}

      /* There is no hardwired zero register, so a store of 0 has to go
	 through a register; the movsi expander forces that.  */
    }

  fatal_insn ("output_move_single:", gen_rtx_SET (dst, src));
  return "";
}

/* Emit a converting load for one of the extendMN2 patterns.  SUFFIX is the
   ld size/signedness suffix -- "b", "ub", "h" or "uh".  Alternative 0 is a
   register source, alternative 1 memory; x-prefix the memory form when the
   address needs a displacement, and let the assembler narrow it.  */

const char *
c33_output_extend (rtx *operands, const char *suffix)
{
  static char buf[32];
  rtx src = operands[1];

  if (REG_P (src) || SUBREG_P (src))
    sprintf (buf, "ld.%s\t%%0,%%1", suffix);
  else
    {
      rtx addr = XEXP (src, 0);

      if (GET_CODE (addr) == POST_INC)
	sprintf (buf, "ld.%s\t%%0,[%%1]+", suffix);
      else if (REG_P (addr) || SUBREG_P (addr))
	sprintf (buf, "ld.%s\t%%0,[%%1]", suffix);
      else if (c33_dp_relative_address_p (addr))
	sprintf (buf, "%%p1ld.%s\t%%0,[%%%%r15]", suffix);
      else
	{
	  c33_check_sep_data (addr, src);
	  sprintf (buf, "xld.%s\t%%0,[%%1]", suffix);
	}
    }

  return buf;
}

/* How wide an ld actually assembles to.
   ------------------------------------
   A wide operand is reached by prefixing ld with up to two "ext imm13"
   instructions, two bytes each, and an x-prefixed mnemonic lets the
   assembler pick the narrowest that works (core manual 5.6).  How many
   bits one ext buys depends on whether the ld itself has an immediate
   field to concatenate with:

     ld.w %rd,imm6         imm6, signed             6, 19 or 32 bits
     ld.w %rd,[%sp+imm6]   imm6, unsigned, scaled   6, 19 or 32 bits
     ld.w %rd,[%rb]        no field at all          0, 13 or 26 bits

   so a general register never reaches a nonzero displacement in two
   bytes, while %sp does.  These ranges were measured by assembling each
   boundary rather than read off the manual, which does not spell out what
   gas will and will not narrow.

   Declaring this honestly is worth more than it looks.  Every stack slot
   reference used to claim six bytes when it assembles to two, which left
   shorten_branches sizing each function at up to three times its real
   extent and extending branches to reach across the difference, and left
   in_delay_slot -- which keys off length == 2 -- refusing to put any
   stack traffic in a delay slot.

   Overestimating is merely wasteful.  Underestimating would hand a branch
   a displacement it cannot reach, so every case that is not provably
   narrow falls through to the widest form.  */

/* Bytes needed to materialise the constant V with ld.w.  */

static int
c33_const_length (HOST_WIDE_INT v)
{
  if (IN_RANGE (v, -32, 31))
    return 2;
  if (IN_RANGE (v, -262144, 262143))
    return 4;
  return 6;
}

/* Bytes needed for an ld referencing MEM.  */

static int
c33_mem_length (rtx mem)
{
  rtx addr = XEXP (mem, 0);
  rtx base, off;

  /* [%rb] and [%rb]+ need no prefix at all.  */
  if (REG_P (addr) || SUBREG_P (addr) || GET_CODE (addr) == POST_INC)
    return 2;

  if (GET_CODE (addr) != PLUS)
    /* A default-data-area symbol, whose %p prints both ext prefixes
       unconditionally, or an absolute one, which needs the R_C33_H/M/L
       triple.  Six either way.  */
    return 6;

  base = XEXP (addr, 0);
  off = XEXP (addr, 1);
  if (CONST_INT_P (base))
    std::swap (base, off);

  if (!CONST_INT_P (off) || !(REG_P (base) || SUBREG_P (base)))
    return 6;

  {
    HOST_WIDE_INT d = INTVAL (off);

    /* gas drops a zero displacement, leaving the bare [%rb] form.  */
    if (d == 0)
      return 2;
    if (d < 0)
      return 6;

    if (REG_P (base) && REGNO (base) == STACK_POINTER_REGNUM)
      {
	unsigned size = GET_MODE_SIZE (GET_MODE (mem));

	if (size == 0)
	  return 6;

	/* The unextended [%sp+imm6] displacement is scaled by the transfer
	   size, so a word reaches 63 * 4 bytes up the frame.  Anything not
	   exactly divisible cannot use this form -- and note that gas does
	   not diagnose one that is not, it just truncates.  What keeps GCC
	   from ever writing such a reference is the alignment test in
	   c33_legitimate_address_p, not anything here.  */
	if (d % size == 0 && d / size <= 63)
	  return 2;

	/* Extended, the displacement is a raw byte count: imm13:imm6.  */
	return d <= 524287 ? 4 : 6;
      }

    /* No imm6 to concatenate with, so one ext carries all 13 bits.  */
    return d <= 8191 ? 4 : 6;
  }
}

/* Bytes needed for a bset/bclr/bnot/btst memory operation.  These patterns
   have different RTL shapes, so find their single MEM rather than depending
   on an operand number.  The ext ranges match an ordinary byte load from a
   general base: 0, 13, or 26 displacement bits.  */

int
c33_bit_length (rtx_insn *insn)
{
  subrtx_iterator::array_type array;
  FOR_EACH_SUBRTX (iter, array, PATTERN (insn), NONCONST)
    if (MEM_P (*iter))
      return c33_mem_length (const_cast<rtx> (*iter));

  gcc_unreachable ();
}

/* The constant second operand of INSN's arithmetic, or NULL_RTX if it has
   none.  The flag-setting twins are a PARALLEL that sets both the flags
   and a register, and it is the register's SET that carries the plain
   operation, so prefer it; cmp is a bare SET whose source is the compare
   itself.  Either way the operand wanted is the second of a binary rtx,
   which is also what keeps the (const_int 0) in a set_flags pattern's
   compare from being mistaken for it.  */

static rtx
c33_alu_immediate (rtx_insn *insn)
{
  rtx pat = PATTERN (insn), set = NULL_RTX, src;
  rtx_code code;

  if (GET_CODE (pat) == SET)
    set = pat;
  else if (GET_CODE (pat) == PARALLEL)
    for (int i = 0; i < XVECLEN (pat, 0); i++)
      {
	rtx e = XVECEXP (pat, 0, i);

	if (GET_CODE (e) != SET)
	  continue;
	set = e;
	if (!(REG_P (SET_DEST (e)) && REGNO (SET_DEST (e)) == CC_REGNUM))
	  break;
      }

  if (set == NULL_RTX)
    return NULL_RTX;

  src = SET_SRC (set);
  code = GET_CODE (src);

  if (GET_RTX_LENGTH (code) >= 2
      && GET_RTX_FORMAT (code)[1] == 'e'
      && CONST_INT_P (XEXP (src, 1)))
    return XEXP (src, 1);

  return NULL_RTX;
}

/* Implement "length" for the ALU patterns that take a constant.  Same ext
   mechanism as the loads (see c33_move_length), but the imm6 field is
   read differently depending on the instruction, so the ranges are not
   the same and were measured separately:

     cmp, and, or, xor   imm6 signed     -32..31,  +/-2^18       else 6
     add, sub            imm6 unsigned      0..63,  0..2^19-1    else 6

   UNS picks between them.  add and sub print a negative constant as the
   opposite operation on its magnitude -- "add %r4,-5" comes out as
   "xsub %r4,5" -- so for those the width is that of |v|, not of a value
   the unsigned field could never hold.  */

int
c33_alu_length (rtx_insn *insn, int uns)
{
  rtx imm = c33_alu_immediate (insn);
  HOST_WIDE_INT v;

  if (imm == NULL_RTX)
    return 2;

  v = INTVAL (imm);

  if (uns)
    {
      if (v < 0)
	{
	  if (v < -524287)
	    return 6;
	  v = -v;
	}
      if (IN_RANGE (v, 0, 63))
	return 2;
      return v <= 524287 ? 4 : 6;
    }

  if (IN_RANGE (v, -32, 31))
    return 2;
  return IN_RANGE (v, -262144, 262143) ? 4 : 6;
}

/* Implement "length" for the shifts, which do not use ext at all -- the
   count sits in the instruction, and how much of it fits depends on the
   core.  ADV and PE take the whole imm5, so every constant shift is two
   bytes.  The original C33 holds only 8, and gas reaches further by
   repeating the instruction: "sll %r4,31" is four sll of 8, 8, 8, 7.

   Both halves of that were wrong before.  The flat 4 was an
   underestimate on the base core past a shift of 16 -- the direction
   that can hand a branch a displacement it cannot reach -- and an
   overestimate everywhere on the cores we actually build for, which kept
   every constant shift out of a delay slot.

   The core flag has to be passed to gas as well for the wide form to
   assemble; ASFLAGS in samo-lib/Mk/rules.mk does that.  */

int
c33_shift_length (rtx_insn *insn)
{
  rtx imm = c33_alu_immediate (insn);
  HOST_WIDE_INT n;

  if (imm == NULL_RTX)
    return 2;

  if (TARGET_C33_ADV || TARGET_C33_PE)
    return 2;

  n = INTVAL (imm);
  if (n <= 8)
    return 2;
  if (n > 31)
    n = 31;

  return 2 * ((n + 7) / 8);
}

/* True if INSN reads or writes %sp, in any form -- as a register, or as
   the base of a [%sp+N] reference.  Such an insn may not go in a *call's*
   delay slot; see the in_call_delay_slot attribute.  */

bool
c33_uses_sp_p (rtx_insn *insn)
{
  return refers_to_regno_p (STACK_POINTER_REGNUM, STACK_POINTER_REGNUM + 1,
			    PATTERN (insn), NULL);
}

/* Implement the "length" attribute for the move and extend patterns.
   Computed from the operands rather than declared per alternative,
   because the memory alternatives cover everything from a two-byte
   [%rb] to a six-byte absolute address.  */

int
c33_move_length (rtx_insn *insn)
{
  rtx set = single_set (insn);
  rtx dst, src;

  gcc_assert (set != NULL_RTX);

  dst = SET_DEST (set);
  src = SET_SRC (set);

  /* The extendMN2 patterns are an ld like any other, wrapped in the
     extension the size suffix already performs.  */
  if (GET_CODE (src) == ZERO_EXTEND || GET_CODE (src) == SIGN_EXTEND)
    src = XEXP (src, 0);

  if ((MEM_P (dst) && c33_fp_reg_p (src))
      || (MEM_P (src) && c33_fp_reg_p (dst)))
    return 4;
  if (MEM_P (dst))
    return c33_mem_length (dst);
  if (MEM_P (src))
    return c33_mem_length (src);

  if (CONST_INT_P (src))
    return c33_const_length (INTVAL (src));

  /* A float constant, or the address of a symbol: the assembler may well
     narrow these, but the value is not known here, so assume it cannot.  */
  if (CONSTANT_P (src))
    return 6;

  /* Register to register, including the %sp special-register forms.  */
  return 2;
}

/* The assembler spells the low word as %sN and the low double as %dN.  */
bool
c33_fp_reg_p (rtx op)
{
  return REG_P (op) && C33_FP_REGNO_P (REGNO (op));
}

/* The displacement is in bytes. A post-increment encodes the amount
   explicitly, and the stack form gets an extra displacement bit.  */
bool
c33_fp_memory_p (rtx op)
{
  if (!TARGET_C33_MMU || !MEM_P (op))
    return false;
  rtx addr = XEXP (op, 0);
  if (GET_CODE (addr) == POST_INC)
    return !rtx_equal_p (XEXP (addr, 0), stack_pointer_rtx);
  if (REG_P (addr))
    return true;
  if (GET_CODE (addr) != PLUS || !REG_P (XEXP (addr, 0))
      || !CONST_INT_P (XEXP (addr, 1)))
    return false;
  int limit = REGNO (XEXP (addr, 0)) == STACK_POINTER_REGNUM ? 4096 : 2048;
  return IN_RANGE (INTVAL (XEXP (addr, 1)), -limit, limit - 1);
}

/* Integer loads and stores have unsigned displacements. Splitting a
   double into two words also requires an offsettable address.  */
bool
c33_fp_word_memory_p (rtx op)
{
  rtx addr = XEXP (op, 0);
  if (GET_CODE (addr) == PLUS && CONST_INT_P (XEXP (addr, 1))
      && INTVAL (XEXP (addr, 1)) < 0)
    return false;
  return GET_MODE (op) == SFmode || offsettable_nonstrict_memref_p (op);
}

const char *
c33_output_fp_move (rtx *operands)
{
  rtx dst = operands[0], src = operands[1];
  bool wide = GET_MODE (dst) == DFmode;
  gcc_assert (c33_fp_reg_p (dst) || c33_fp_reg_p (src));
  if (MEM_P (src))
    {
      bool inc = GET_CODE (XEXP (src, 0)) == POST_INC;
      if (wide)
	return inc ? "vld.d\t%v0,[%1]+8" : "vld.d\t%v0,[%1]";
      return inc ? "vld.w\t%v0,[%1]+4" : "vld.w\t%v0,[%1]";
    }
  if (MEM_P (dst))
    {
      bool inc = GET_CODE (XEXP (dst, 0)) == POST_INC;
      if (wide)
	return inc ? "vst.d\t[%0]+8,%v1" : "vst.d\t[%0],%v1";
      return inc ? "vst.w\t[%0]+4,%v1" : "vst.w\t[%0],%v1";
    }
  if (!wide)
    return "fmov.s\t%0,%1";
  if (!c33_fp_reg_p (src))
    return "fmov.s\t%s0,%1\n\tvins.w\t%v0,1,%R1";
  if (!c33_fp_reg_p (dst))
    return "fmov.s\t%0,%s1\n\tvget.w\t%R0,%v1,1";
  return "fmov.d\t%0,%1";
}

/* Split a GPR-only DFmode move after allocation. A pair in a register
   operand can start at an odd register, where an argument arrives.  */

void
c33_split_movdf (rtx *operands)
{
  rtx dst[2], src[2];
  bool high_first = false;

  if (MEM_P (operands[0]))
    {
      dst[0] = adjust_address (operands[0], SImode, 0);
      dst[1] = adjust_address (operands[0], SImode, UNITS_PER_WORD);
    }
  else
    {
      dst[0] = gen_rtx_REG (SImode, true_regnum (operands[0]));
      dst[1] = gen_rtx_REG (SImode, true_regnum (operands[0]) + 1);
    }

  if (MEM_P (operands[1]))
    {
      src[0] = adjust_address (operands[1], SImode, 0);
      src[1] = adjust_address (operands[1], SImode, UNITS_PER_WORD);
      high_first = reg_overlap_mentioned_p (dst[0], src[1]);
    }
  else if (CONSTANT_P (operands[1]))
    {
      HOST_WIDE_INT high, low;

      const_double_split (operands[1], &high, &low);
      src[0] = gen_int_mode (low, SImode);
      src[1] = gen_int_mode (high, SImode);
    }
  else
    {
      src[0] = gen_rtx_REG (SImode, true_regnum (operands[1]));
      src[1] = gen_rtx_REG (SImode, true_regnum (operands[1]) + 1);
      high_first = REG_P (dst[0]) && REGNO (dst[0]) == REGNO (src[1]);
    }

  emit_insn (gen_rtx_SET (dst[high_first], src[high_first]));
  emit_insn (gen_rtx_SET (dst[!high_first], src[!high_first]));
}

/* Branch to operands[3] on floating-point condition operands[0] with fcmp.
   An unordered pair has no branch of its own, but a value that differs from
   itself is a NaN.  */

void
c33_expand_fp_branch (rtx *operands)
{
  enum rtx_code code = GET_CODE (operands[0]);
  machine_mode mode = GET_MODE (operands[1]);
  rtx a = operands[1];
  rtx b = force_reg (mode, operands[2]);
  rtx label = operands[3];
  auto branch = [mode] (enum rtx_code cond, rtx x, rtx y, rtx target)
    {
      rtx test = gen_rtx_fmt_ee (cond, VOIDmode, x, y);

      emit_jump_insn (mode == SFmode
		      ? gen_cbranchsf4_insn (test, x, y, target)
		      : gen_cbranchdf4_insn (test, x, y, target));
    };

  if (code == UNORDERED)
    {
      branch (NE, a, a, label);
      if (!rtx_equal_p (a, b))
	branch (NE, b, b, label);
    }
  else if (code == ORDERED && !rtx_equal_p (a, b))
    {
      rtx_code_label *done = gen_label_rtx ();

      branch (NE, a, a, done);
      branch (EQ, b, b, label);
      emit_label (done);
    }
  else if (code == ORDERED)
    branch (EQ, a, a, label);
  else
    branch (code, a, b, label);
}

/* Compare the binary32 encoding to zero.  Both signs of zero compare
   equal.  The intervals stop at the infinities so that either sign of
   NaN is unordered.  The C33 doesn't report floating-point exceptions.  */
void
c33_expand_sf_zero_branch (rtx *operands)
{
  rtx bits = gen_lowpart (SImode, operands[1]);
  rtx_code_label *label = as_a <rtx_code_label *> (operands[3]);
  rtx inf = GEN_INT (0x7f800000);
  enum rtx_code code = GET_CODE (operands[0]);
  rtx test;

  switch (code)
    {
    case EQ:
    case NE:
      test = expand_simple_binop (SImode, PLUS, bits, bits, NULL_RTX, 1,
                                  OPTAB_DIRECT);
      emit_cmp_and_jump_insns (test, const0_rtx, code, NULL_RTX, SImode, 0,
                               label);
      break;
    case GT:
    case LT:
      /* Map the first nonzero magnitude to zero.  */
      test = expand_simple_binop (SImode, PLUS, bits,
                                  code == GT ? constm1_rtx : GEN_INT (0x7fffffff),
                                  NULL_RTX, 1, OPTAB_DIRECT);
      emit_cmp_and_jump_insns (test, inf, LTU, NULL_RTX, SImode, 1, label);
      break;
    case GE:
      /* +0 through +Inf, or -0.  */
      emit_cmp_and_jump_insns (bits, inf, LEU, NULL_RTX, SImode, 1, label);
      emit_cmp_and_jump_insns (bits, gen_int_mode (0x80000000, SImode),
                               EQ, NULL_RTX, SImode, 0, label);
      break;
    case LE:
      /* -0 through -Inf are signed integers from INT_MIN to -2^23.  */
      emit_cmp_and_jump_insns (bits, GEN_INT (-0x800000), LE, NULL_RTX,
                               SImode, 0, label);
      emit_cmp_and_jump_insns (bits, const0_rtx, EQ, NULL_RTX, SImode, 0,
                               label);
      break;
    default:
      gcc_unreachable ();
    }
}

machine_mode
c33_select_cc_mode (enum rtx_code cond, rtx op0, rtx op1)
{
  /* Without the FPU of the extended core, single precision comparisons
     against zero expand into integer branches and the remaining
     floating-point comparisons use libgcc.  */
  if (GET_MODE_CLASS (GET_MODE (op0)) == MODE_FLOAT)
    {
      gcc_assert (TARGET_C33_MMU);
      return CCFPmode;
    }

  /* CCNZmode means "the flags are left over from an ALU operation", where
     only N and Z are meaningful.  The C33 can branch on Z (jreq/jrne) but
     has no branch on the sign bit alone -- jrlt tests N against V, which is
     only right after a cmp -- so LT and GE must go through a real compare.  */
  if (op1 == const0_rtx
      && (cond == EQ || cond == NE)
      && (GET_CODE (op0) == PLUS || GET_CODE (op0) == MINUS
	  || GET_CODE (op0) == NEG || GET_CODE (op0) == AND
	  || GET_CODE (op0) == IOR || GET_CODE (op0) == XOR
	  || GET_CODE (op0) == NOT || GET_CODE (op0) == ASHIFT
	  || GET_CODE (op0) == LSHIFTRT || GET_CODE (op0) == ASHIFTRT))
    return CCNZmode;

  return CCmode;
}




/* The integer save block is a prefix of %r0-%r15 for pushn/popn.
   On C33ext save only the modified nonvolatile SIMD registers.  A scalar
   definition clears upper lanes, so each saved slot is a whole register.  */
struct c33_saves
{
  int highest;
  unsigned int vectors;

  int pushed () const { return 4 * (highest + 1); }

  int size () const
  {
    if (!vectors)
      return pushed ();
    /* The caller's outgoing base, four bytes above the return PC, is
       16-byte aligned.  Keep each transfer in a single cache line.  */
    return ROUND_UP (pushed () + 4, 16) - 4 + 16 * popcount_hwi (vectors);
  }
};

static c33_saves
c33_saved_regs (void)
{
  int i;
  bool interrupt_handler = c33_interrupt_function_p (current_function_decl);
  int highest = -1;

  if (interrupt_handler)
    {
      /* Preserve every general register the handler actually uses, plus
	 anything a callee of the handler might clobber.  */
      int calls_others = !crtl->is_leaf;

      for (i = 0; i < 16; i++)
	if (df_regs_ever_live_p (i) || (calls_others && call_used_or_fixed_reg_p (i)))
	  highest = i;
    }
  else
    {
      for (i = C33_FIRST_SAVED_REG; i <= C33_LAST_SAVED_REG; i++)
	if (df_regs_ever_live_p (i) && ! call_used_or_fixed_reg_p (i))
	  highest = i;

      /* A frame pointer lives in %r3 and must be preserved too.  */
      if (frame_pointer_needed && highest < HARD_FRAME_POINTER_REGNUM)
	highest = HARD_FRAME_POINTER_REGNUM;

      /* A function that calls __builtin_eh_return also saves the exception
	 data registers, %r4 and %r5, just above the callee-saved block: the
	 unwinder stores the landing pad's values into those slots and the
	 eh_return epilogue loads them (see c33_expand_eh_return).  */
      if (crtl->calls_eh_return)
	highest = C33_EH_LAST_DATA_REG;
    }

  unsigned int vectors = 0;
  if (TARGET_C33_MMU)
    for (i = FIRST_FP_REGNUM; i < FIRST_PSEUDO_REGISTER; ++i)
      {
	bool used = df_regs_ever_live_p (i);
	bool clobbered = call_used_or_fixed_reg_p (i);
	if (interrupt_handler ? used || (!crtl->is_leaf && clobbered)
			      : !clobbered && (used || crtl->calls_eh_return))
	  vectors |= 1U << (i - FIRST_FP_REGNUM);
      }
  return { highest, vectors };
}

/* Add DELTA to the stack pointer.  DELTA is a byte count; negative grows
   the stack.  Emits the add/sub %sp,imm10 form when it fits, otherwise
   materialises the amount in a scratch register.  */

static void
c33_adjust_sp (HOST_WIDE_INT delta, bool frame_related)
{
  rtx insn;

  if (delta == 0)
    return;

  if (IN_RANGE (delta, -C33_MAX_SP_ADJUST, C33_MAX_SP_ADJUST)
      && (delta & 3) == 0)
    insn = emit_insn (gen_add_sp_imm (GEN_INT (delta)));
  else
    /* Out of reach of add/sub %sp,imm10, which cannot be ext-extended.  Go
       through %r14, which is call-clobbered and dead at prologue/epilogue
       time; the pattern clobbers it explicitly.  */
    insn = emit_insn (gen_add_sp_big (GEN_INT (delta)));

  if (frame_related)
    {
      RTX_FRAME_RELATED_P (insn) = 1;
      add_reg_note (insn, REG_FRAME_RELATED_EXPR,
		    gen_rtx_SET (stack_pointer_rtx,
				 plus_constant (Pmode, stack_pointer_rtx,
						delta)));
    }
}

/* Normally one SP adjustment covers all locals and vector saves.
   For a large frame, move SP in two steps so the transfers always fit
   the signed 13-bit stack displacement and never need a scratch GPR.  */
static void
c33_adjust_frame (const c33_saves &saves, int frame_size, bool prologue)
{
  if (!saves.vectors)
    {
      int delta = frame_size - saves.pushed ();
      c33_adjust_sp (prologue ? -delta : delta, prologue);
      return;
    }

  int area = saves.size ();
  int split = frame_size - saves.pushed () > 4096 ? area : frame_size;
  if (prologue)
    c33_adjust_sp (saves.pushed () - split, true);
  else
    c33_adjust_sp (frame_size - split, false);

  int offset = split - area;
  for (unsigned int mask = saves.vectors; mask; mask &= mask - 1)
    {
      int r = FIRST_FP_REGNUM + ctz_hwi (mask);
      rtx reg = gen_rtx_REG (V4SImode, r);
      rtx mem = gen_frame_mem (V4SImode,
			       plus_constant (Pmode, stack_pointer_rtx, offset));
      if (prologue)
	{
	  rtx insn = emit_insn (gen_movv4si (mem, reg));
	  RTX_FRAME_RELATED_P (insn) = 1;
	}
      else
	emit_insn (gen_movv4si (reg, mem));
      offset += 16;
    }
  if (prologue)
    c33_adjust_sp (split - frame_size, true);
  else
    c33_adjust_sp (split - saves.pushed (), false);
}

static int c33_frame_size (poly_int64, const c33_saves &);

void
expand_prologue (void)
{
  c33_saves saves = c33_saved_regs ();
  int actual_fsize = c33_frame_size (get_frame_size (), saves);
  int highest = saves.highest;
  int i;

  if (flag_stack_usage_info)
    current_function_static_stack_size = actual_fsize;

  /* Save the callee-saved block with a single pushn %rHIGHEST.  This both
     stores the registers and moves %sp down by 4 * (highest + 1).

     The pattern is an unspec, which says nothing to the CFI machinery, so
     the note spells out what it does: %r0 lands at the new %sp and %rN
     just below the old one (core manual 2.4.2).  Addresses in a PARALLEL
     note are relative to %sp before the insn.  */
  if (highest >= 0)
    {
      rtx insn = emit_insn (gen_pushn (GEN_INT (highest)));
      rtx note = gen_rtx_PARALLEL (VOIDmode, rtvec_alloc (highest + 2));

      XVECEXP (note, 0, 0)
	= gen_rtx_SET (stack_pointer_rtx,
		       plus_constant (Pmode, stack_pointer_rtx,
				      -4 * (highest + 1)));
      for (i = 0; i <= highest; i++)
	XVECEXP (note, 0, i + 1)
	  = gen_rtx_SET (gen_frame_mem (SImode,
					plus_constant (Pmode, stack_pointer_rtx,
						       4 * (i - highest - 1))),
			 gen_rtx_REG (SImode, i));
      RTX_FRAME_RELATED_P (insn) = 1;
      add_reg_note (insn, REG_FRAME_RELATED_EXPR,
		    c33_all_frame_related (note));
    }

  /* Then carve out the local frame and any outgoing argument area.  */
  c33_adjust_frame (saves, actual_fsize, true);

  if (frame_pointer_needed)
    {
      rtx insn = emit_move_insn (hard_frame_pointer_rtx, stack_pointer_rtx);
      RTX_FRAME_RELATED_P (insn) = 1;
    }
}

/* popn %rHIGHEST, which reloads %r0..%rHIGHEST and moves %sp up past
   them.  */

static rtx
c33_gen_popn (int highest)
{
  rtvec v = rtvec_alloc (highest + 3);
  int i;

  RTVEC_ELT (v, 0) = gen_rtx_UNSPEC_VOLATILE (VOIDmode,
					      gen_rtvec (1, GEN_INT (highest)),
					      UNSPECV_POPN);
  RTVEC_ELT (v, 1) = gen_rtx_CLOBBER (VOIDmode, stack_pointer_rtx);
  for (i = 0; i <= highest; i++)
    RTVEC_ELT (v, i + 2) = gen_rtx_CLOBBER (VOIDmode, gen_rtx_REG (SImode, i));
  return gen_rtx_PARALLEL (VOIDmode, v);
}

static void
c33_expand_epilogue_1 (bool sibcall_p, bool eh_return_p)
{
  c33_saves saves = c33_saved_regs ();
  int actual_fsize = c33_frame_size (get_frame_size (), saves);
  int highest = saves.highest;

  /* If a frame pointer was set up, recover %sp from it: the frame may have
     been extended dynamically by alloca.

     That is not enough on its own.  expand_prologue establishes the frame
     pointer *after* carving out the locals, so it marks the bottom of the
     frame and not the top -- which is what INITIAL_ELIMINATION_OFFSET
     assumes, so it is the frame pointer that has to stay put.  Restoring
     %sp from it therefore puts %sp back where it already was and gives
     nothing back, and the popn below then reads the saved registers from
     the wrong end of the frame and ret returns to whatever was there.

     So the fixed local and outgoing-argument area is given back either
     way, and the frame pointer only undoes an alloca.  */
  if (frame_pointer_needed)
    emit_move_insn (stack_pointer_rtx, hard_frame_pointer_rtx);

  c33_adjust_frame (saves, actual_fsize, false);

  /* The ordinary return from a function that calls __builtin_eh_return
     leaves the exception data registers alone: %r4 holds its return value.
     popn restores from %r0 upwards, so stop at %r3 and step over their
     slots.  */
  if (crtl->calls_eh_return && !eh_return_p)
    {
      gcc_assert (highest == C33_EH_LAST_DATA_REG);
      emit_insn (c33_gen_popn (C33_LAST_SAVED_REG));
      c33_adjust_sp (4 * (C33_EH_LAST_DATA_REG - C33_LAST_SAVED_REG), false);
    }
  else if (highest >= 0)
    emit_insn (c33_gen_popn (highest));

  /* The unwinder's path out: %sp moves on to the handler's frame, where
     c33_expand_eh_return left the handler address for ret to pop.  %r14 is
     free here, as in c33_adjust_sp.  */
  if (eh_return_p)
    {
      rtx tmp = gen_rtx_REG (Pmode, 14);

      emit_move_insn (tmp, stack_pointer_rtx);
      emit_insn (gen_addsi3 (tmp, tmp, EH_RETURN_STACKADJ_RTX));
      emit_move_insn (stack_pointer_rtx, tmp);
    }

  /* ret pops the return address that call pushed (core manual 2.4.4);
     there is no link register to jump through.  An interrupt pushed PSR as
     well, so a handler has to leave through reti instead.  */
  if (sibcall_p)
    return;
  if (c33_interrupt_function_p (current_function_decl))
    emit_jump_insn (gen_return_interrupt ());
  else
    emit_jump_insn (gen_return_internal ());
}

void
expand_epilogue (bool sibcall_p)
{
  c33_expand_epilogue_1 (sibcall_p, false);
}

/* The split of eh_return_internal, once the frame is known.  */

void
c33_expand_eh_return_epilogue (void)
{
  c33_expand_epilogue_1 (false, true);
}

/* Expand __builtin_eh_return, as i386 does.  The epilogue will add the
   stack adjustment in EH_RETURN_STACKADJ_RTX to %sp before its ret, so the
   ret pops the word just below the handler frame's stack address: the arg
   pointer (this function's CFA) plus the adjustment, less a word.  Store
   HANDLER there.  The store is volatile because nothing in this function
   reads it back.  */

void
c33_expand_eh_return (rtx handler)
{
  rtx addr = expand_simple_binop (Pmode, PLUS, arg_pointer_rtx,
				  EH_RETURN_STACKADJ_RTX, NULL_RTX, 0,
				  OPTAB_DIRECT);
  addr = force_reg (Pmode, plus_constant (Pmode, addr, -UNITS_PER_WORD));
  rtx slot = gen_rtx_MEM (Pmode, addr);

  MEM_VOLATILE_P (slot) = 1;
  emit_move_insn (slot, force_reg (Pmode, handler));
  emit_jump_insn (gen_eh_return_internal ());
  emit_barrier ();
}

/* Expand atomic_compare_and_swap<mode>; see ATOMICS in c33.md.  The insn
   compares zero-extended values, so the expected value is extended from
   the operation's own mode: a QImode -1 has to match the 255 that ld.ub
   loads.  */

/* The extended core's ll.w and sc.w operate on words.  For a byte or a halfword
   at ADDR, set *WORD to the address of the word holding it, *SHIFT to the
   field's bit offset in that word (the C33 is little-endian) and *MASK to
   the field's bits.  */

static void
c33_subword (machine_mode mode, rtx addr, rtx *word, rtx *shift, rtx *mask)
{
  *word = expand_simple_binop (SImode, AND, addr, GEN_INT (-4), NULL_RTX, 1,
			       OPTAB_LIB_WIDEN);
  *word = force_reg (SImode, *word);
  *shift = expand_simple_binop (SImode, AND, addr, GEN_INT (3), NULL_RTX, 1,
				OPTAB_LIB_WIDEN);
  *shift = expand_simple_binop (SImode, ASHIFT, *shift, GEN_INT (3),
				NULL_RTX, 1, OPTAB_LIB_WIDEN);
  *shift = force_reg (SImode, *shift);
  *mask = expand_simple_binop (SImode, ASHIFT,
			       force_reg (SImode,
					  GEN_INT (GET_MODE_MASK (mode))),
			       *shift, NULL_RTX, 1, OPTAB_LIB_WIDEN);
  *mask = force_reg (SImode, *mask);
}

/* VALUE, zero-extended, shifted into the field at SHIFT.  */

static rtx
c33_shift_in (rtx value, rtx shift)
{
  return force_reg (SImode, expand_simple_binop (SImode, ASHIFT, value, shift,
						 NULL_RTX, 1,
						 OPTAB_LIB_WIDEN));
}

/* Set OLD to the field of OLD_WORD at MASK and SHIFT, zero-extended.  */

static void
c33_shift_out (rtx old, rtx old_word, rtx mask, rtx shift)
{
  rtx field = expand_simple_binop (SImode, AND, old_word, mask, NULL_RTX, 1,
				   OPTAB_LIB_WIDEN);
  field = expand_simple_binop (SImode, LSHIFTRT, field, shift, old, 1,
			       OPTAB_LIB_WIDEN);
  if (field != old)
    emit_move_insn (old, field);
}

/* Emit a memory barrier (c33_memory_barrier in c33.md).  */

void
c33_emit_memory_barrier (void)
{
  rtx mem = gen_rtx_MEM (BLKmode, gen_rtx_SCRATCH (Pmode));
  MEM_VOLATILE_P (mem) = 1;
  emit_insn (gen_c33_memory_barrier (mem));
}

/* An _Atomic type of eight bytes is aligned to eight, the alignment for
   which ll.d and sc.d are defined.  A plain long long or double keeps the
   alignment of a word.  */

static unsigned int
c33_atomic_align_for_mode (machine_mode mode)
{
  return known_eq (GET_MODE_BITSIZE (mode), 64) ? 64 : 0;
}

/* The barrier before an atomic operation with memory model MODEL: release
   semantics keep earlier accesses before it.  */

static void
c33_pre_atomic_barrier (enum memmodel model)
{
  if (is_mm_release (model) || is_mm_acq_rel (model) || is_mm_seq_cst (model))
    c33_emit_memory_barrier ();
}

/* The barrier after it: acquire semantics keep later accesses after it.  */

static void
c33_post_atomic_barrier (enum memmodel model)
{
  if (is_mm_consume (model) || is_mm_acquire (model) || is_mm_acq_rel (model)
      || is_mm_seq_cst (model))
    c33_emit_memory_barrier ();
}

/* Expand atomic_compare_and_swap<mode>. The barriers follow the success
   model, which is at least as strong as the failure model.  */

void
c33_expand_compare_and_swap (rtx operands[])
{
  machine_mode mode = GET_MODE (operands[2]);
  enum memmodel model = memmodel_from_int (INTVAL (operands[6]));
  rtx addr = force_reg (Pmode, XEXP (operands[2], 0));
  rtx expected = force_reg (SImode, convert_modes (SImode, mode,
						   operands[3], 1));
  rtx desired = force_reg (SImode, convert_modes (SImode, mode,
						  operands[4], 1));
  rtx old = gen_reg_rtx (SImode);

  c33_pre_atomic_barrier (model);
  if (TARGET_C33_MMU && mode == SImode)
    emit_insn (gen_c33_llsc_cas (old, addr, expected, desired));
  else if (TARGET_C33_MMU)
    {
      rtx word, shift, mask;

      c33_subword (mode, addr, &word, &shift, &mask);
      rtx old_word = gen_reg_rtx (SImode);
      emit_insn (gen_c33_llsc_cas_masked (old_word, word, mask,
					  c33_shift_in (expected, shift),
					  c33_shift_in (desired, shift)));
      c33_shift_out (old, old_word, mask, shift);
    }
  else
    emit_insn (gen_c33_cas (mode, old, addr, expected, desired));
  c33_post_atomic_barrier (model);
  emit_move_insn (operands[1], gen_lowpart (mode, old));
  emit_store_flag_force (operands[0], EQ, old, expected, SImode, 1, 1);
}

/* Expand atomic_exchange<mode>: operand 0 is the old value, operand 1 the
   memory and operand 2 the new value.  */

void
c33_expand_exchange (rtx operands[])
{
  machine_mode mode = GET_MODE (operands[1]);
  enum memmodel model = memmodel_from_int (INTVAL (operands[3]));
  rtx addr = force_reg (Pmode, XEXP (operands[1], 0));
  rtx old = gen_reg_rtx (SImode);
  rtx value = force_reg (SImode, convert_modes (SImode, mode,
						operands[2], 1));

  c33_pre_atomic_barrier (model);
  if (TARGET_C33_MMU && mode == SImode)
    emit_insn (gen_c33_llsc_xchg (old, addr, value));
  else if (TARGET_C33_MMU)
    {
      rtx word, shift, mask;

      c33_subword (mode, addr, &word, &shift, &mask);
      rtx old_word = gen_reg_rtx (SImode);
      emit_insn (gen_c33_llsc_xchg_masked (old_word, word, mask,
					   c33_shift_in (value, shift)));
      c33_shift_out (old, old_word, mask, shift);
    }
  else
    emit_insn (gen_c33_xchg (mode, old, addr, value));
  c33_post_atomic_barrier (model);
  emit_move_insn (operands[0], gen_lowpart (mode, old));
}

/* Typical stack layout should looks like this after the function's prologue:

                            |    |
                              --                       ^
                            |    | \                   |
                            |    |   arguments saved   | Increasing
                            |    |   on the stack      |  addresses
    PARENT   arg pointer -> |    | /
  -------------------------- ---- -------------------
                            |    | - space for argument split between regs & stack
			      --
    CHILD                   |    | \    <-- (return address here)
                            |    |   other call
                            |    |   saved registers
                            |    | /
                              --
        frame pointer ->    |    | \             ___
                            |    |   local        |
                            |    |   variables    |f
                            |    | /              |r
                              --                  |a
                            |    | \              |m
                            |    |   outgoing     |e
                            |    |   arguments    |    | Decreasing
    (hard) frame pointer    |    |  /             |    |  addresses
       and stack pointer -> |    | /             _|_   |
  -------------------------- ---- ------------------   V */

/* Whether a stack slot of this function is aligned beyond the 4 bytes the
   hardware keeps %sp to (a local of an aligned(16) type, or a Rust
   #[repr(align(16))] one).  GCC lays such slots out at aligned offsets below
   the frame pointer, so the frame pointer has to be that aligned.  */

static bool
c33_frame_overaligned_p (void)
{
  return crtl->stack_alignment_needed > STACK_BOUNDARY
	 && !c33_interrupt_function_p (current_function_decl);
}

/* The size of the locals area for SIZE bytes of locals: with an over-aligned
   slot, padded below the locals so that the frame pointer, at %sp plus the
   outgoing arguments plus this, is as aligned as %sp after the prologue.  */

poly_int64
c33_frame_locals_size (poly_int64 size)
{
  if (c33_frame_overaligned_p ())
    return ((size + crtl->outgoing_args_size + 15) & -16)
	   - crtl->outgoing_args_size;
  return size;
}

static int
c33_frame_size (poly_int64 size, const c33_saves &saves)
{
  poly_int64 frame_size = (c33_frame_locals_size (size)
			   + saves.size ()
			   + crtl->outgoing_args_size);

  /* A normal call pushes a four-byte return address.  If the caller's stack
     pointer is 16-byte aligned before the call, the callee enters at 12 mod
     16.  Round the complete normal frame to 12 mod 16 so that its outgoing
     argument base is aligned again.  A leaf with an over-aligned local is
     rounded the same way, so that %sp, and with it the frame pointer, is
     16-byte aligned after its prologue.  Interrupt entry has a different
     stack layout and does not participate in this calling convention.  */
  if ((!crtl->is_leaf || c33_frame_overaligned_p ())
      && !c33_interrupt_function_p (current_function_decl))
    frame_size = ((frame_size + UNITS_PER_WORD + 15) & -16)
		 - UNITS_PER_WORD;

  return frame_size;
}

int
compute_frame_size (poly_int64 size)
{
  return c33_frame_size (size, c33_saved_regs ());
}

static void
increment_stack (signed int amount, bool in_prologue)
{
  rtx inc;

  if (amount == 0)
    return;

  inc = GEN_INT (amount);

  if (! CONST_OK_FOR_K (amount))
    {
      rtx reg = gen_rtx_REG (Pmode, 12);

      inc = emit_move_insn (reg, inc);
      if (in_prologue)
	F (inc);
      inc = reg;
    }

  inc = emit_insn (gen_addsi3_clobber_flags (stack_pointer_rtx, stack_pointer_rtx, inc));
  if (in_prologue)
    F (inc);
}




/* Retrieve the data area that has been chosen for the given decl.  */

c33_data_area
c33_get_data_area (tree decl)
{
  if (lookup_attribute ("sda", DECL_ATTRIBUTES (decl)) != NULL_TREE)
    return DATA_AREA_SDA;

  if (lookup_attribute ("tda", DECL_ATTRIBUTES (decl)) != NULL_TREE)
    return DATA_AREA_TDA;

  if (lookup_attribute ("zda", DECL_ATTRIBUTES (decl)) != NULL_TREE)
    return DATA_AREA_ZDA;

  return DATA_AREA_NORMAL;
}

/* Store the indicated data area in the decl's attributes.  */

static void
c33_set_data_area (tree decl, c33_data_area data_area)
{
  tree name;

  switch (data_area)
    {
    case DATA_AREA_SDA: name = get_identifier ("sda"); break;
    case DATA_AREA_TDA: name = get_identifier ("tda"); break;
    case DATA_AREA_ZDA: name = get_identifier ("zda"); break;
    default:
      return;
    }

  DECL_ATTRIBUTES (decl) = tree_cons
    (name, NULL, DECL_ATTRIBUTES (decl));
}

/* Handle an "interrupt" attribute; arguments as in
   struct attribute_spec.handler.  */
static tree
c33_handle_interrupt_attribute (tree *node, tree name,
                                 tree args ATTRIBUTE_UNUSED,
                                 int flags ATTRIBUTE_UNUSED,
                                 bool * no_add_attrs)
{
  if (TREE_CODE (*node) != FUNCTION_DECL)
    {
      warning (OPT_Wattributes, "%qE attribute only applies to functions",
	       name);
      *no_add_attrs = true;
    }

  return NULL_TREE;
}

/* Handle a "sda", "tda" or "zda" attribute; arguments as in
   struct attribute_spec.handler.  */
static tree
c33_handle_data_area_attribute (tree *node, tree name,
                                 tree args ATTRIBUTE_UNUSED,
                                 int flags ATTRIBUTE_UNUSED,
                                 bool * no_add_attrs)
{
  c33_data_area data_area;
  c33_data_area area;
  tree decl = *node;

  /* Implement data area attribute.  */
  if (is_attribute_p ("sda", name))
    data_area = DATA_AREA_SDA;
  else if (is_attribute_p ("tda", name))
    data_area = DATA_AREA_TDA;
  else if (is_attribute_p ("zda", name))
    data_area = DATA_AREA_ZDA;
  else
    gcc_unreachable ();

  switch (TREE_CODE (decl))
    {
    case VAR_DECL:
      if (current_function_decl != NULL_TREE)
	{
          error_at (DECL_SOURCE_LOCATION (decl),
		    "data area attributes cannot be specified for "
		    "local variables");
	  *no_add_attrs = true;
	}

      /* FALLTHRU */

    case FUNCTION_DECL:
      area = c33_get_data_area (decl);
      if (area != DATA_AREA_NORMAL && data_area != area)
	{
	  error ("data area of %q+D conflicts with previous declaration",
                 decl);
	  *no_add_attrs = true;
	}
      break;

    default:
      break;
    }

  return NULL_TREE;
}


/* Return nonzero if FUNC is an interrupt function as specified
   by the "interrupt" attribute.  */

int
c33_interrupt_function_p (tree func)
{
  tree a;
  int ret = 0;

  if (c33_interrupt_cache_p)
    return c33_interrupt_p;

  if (TREE_CODE (func) != FUNCTION_DECL)
    return 0;

  a = lookup_attribute ("interrupt_handler", DECL_ATTRIBUTES (func));
  if (a != NULL_TREE)
    ret = 1;

  else
    {
      a = lookup_attribute ("interrupt", DECL_ATTRIBUTES (func));
      ret = a != NULL_TREE;
    }

  /* Its not safe to trust global variables until after function inlining has
     been done.  */
  if (reload_completed | reload_in_progress)
    c33_interrupt_p = ret;

  return ret;
}


static void
c33_encode_data_area (tree decl, rtx symbol)
{
  int flags;

  /* Map explicit sections into the appropriate attribute */
  if (c33_get_data_area (decl) == DATA_AREA_NORMAL)
    {
      if (DECL_SECTION_NAME (decl))
	{
	  const char *name = DECL_SECTION_NAME (decl);

	  if (streq (name, ".zdata") || streq (name, ".zbss"))
	    c33_set_data_area (decl, DATA_AREA_ZDA);

	  else if (streq (name, ".sdata") || streq (name, ".sbss"))
	    c33_set_data_area (decl, DATA_AREA_SDA);

	  else if (streq (name, ".tdata"))
	    c33_set_data_area (decl, DATA_AREA_TDA);
	}

      /* If no attribute, support -m{zda,sda,tda}=n */
      else
	{
	  int size = int_size_in_bytes (TREE_TYPE (decl));
	  if (size <= 0)
	    ;

	  else if (size <= small_memory_max [(int) SMALL_MEMORY_TDA])
	    c33_set_data_area (decl, DATA_AREA_TDA);

	  else if (size <= small_memory_max [(int) SMALL_MEMORY_SDA])
	    c33_set_data_area (decl, DATA_AREA_SDA);

	  else if (size <= small_memory_max [(int) SMALL_MEMORY_ZDA])
	    c33_set_data_area (decl, DATA_AREA_ZDA);
	}

      if (c33_get_data_area (decl) == DATA_AREA_NORMAL)
	return;
    }

  flags = SYMBOL_REF_FLAGS (symbol);
  switch (c33_get_data_area (decl))
    {
    case DATA_AREA_ZDA: flags |= SYMBOL_FLAG_ZDA; break;
    case DATA_AREA_TDA: flags |= SYMBOL_FLAG_TDA; break;
    case DATA_AREA_SDA: flags |= SYMBOL_FLAG_SDA; break;
    default: gcc_unreachable ();
    }
  SYMBOL_REF_FLAGS (symbol) = flags;
}

static void
c33_encode_section_info (tree decl, rtx rtl, int first)
{
  default_encode_section_info (decl, rtl, first);

  if (VAR_P (decl)
      && (TREE_STATIC (decl) || DECL_EXTERNAL (decl)))
    c33_encode_data_area (decl, XEXP (rtl, 0));
}

/* Construct a JR instruction to a routine that will perform the equivalent of
   the RTL passed in as an argument.  This RTL is a function epilogue that
   pops registers off the stack and possibly releases some extra stack space
   as well.  The code has already verified that the RTL matches these
   requirements.  */



/* Construct a JARL instruction to a routine that will perform the equivalent
   of the RTL passed as a parameter.  This RTL is a function prologue that
   saves some of the registers r20 - r31 onto the stack, and possibly acquires
   some stack space as well.  The code has already verified that the RTL
   matches these requirements.  */

/* True if DECL is large data on the extended core: a writable variable
   of more than -mlarge-data-threshold bytes, or of a size not known here,
   or one in .ldata or .lbss. The direct form [%r15 + doff(X)] reaches
   64 MB past __dp, so large data is placed in .ldata and .lbss, after the
   other data (LARGE_SECTIONS in the linker script), and is reached with
   the 32-bit offset of dp_address. The scheme and the section names are
   x86-64's medium code model.  */

static bool
c33_large_data_p (const_tree decl)
{
  if (!TARGET_ENTRY_DP
      || decl == NULL_TREE
      || !VAR_P (decl)
      || !is_global_var (decl)
      || TREE_READONLY (decl)
      || DECL_THREAD_LOCAL_P (decl))
    return false;

  if (DECL_SECTION_NAME (decl))
    {
      const char *name = DECL_SECTION_NAME (decl);
      return (streq (name, ".ldata")
	      || startswith (name, ".ldata.")
	      || streq (name, ".lbss")
	      || startswith (name, ".lbss."));
    }

  HOST_WIDE_INT size = int_size_in_bytes (TREE_TYPE (decl));
  return size <= 0 || size > c33_large_data_threshold;
}

/* Output a label for DECL, NAME, followed by SIZE bytes of zeros aligned
   to ALIGN bits, in the current section.  */

static void
c33_output_zeros (FILE *file, tree decl, const char *name,
		  unsigned HOST_WIDE_INT size, int align)
{
  ASM_OUTPUT_ALIGN (file, floor_log2 (align / BITS_PER_UNIT));
#ifdef ASM_DECLARE_OBJECT_NAME
  last_assemble_variable_decl = decl;
  ASM_DECLARE_OBJECT_NAME (file, name, decl);
#else
  /* Standard thing is just output label for the object.  */
  ASM_OUTPUT_LABEL (file, name);
#endif /* ASM_DECLARE_OBJECT_NAME */
  ASM_OUTPUT_SKIP (file, size ? size : 1);
}

/* A version of asm_output_aligned_bss() that copes with the special
   data areas of the c33.  */
void
c33_output_aligned_bss (FILE * file,
                         tree decl,
                         const char * name,
                         unsigned HOST_WIDE_INT size,
                         int align)
{
  if (c33_large_data_p (decl))
    {
      switch_to_section (get_named_section (decl, ".lbss", 0));
      c33_output_zeros (file, decl, name, size, align);
      return;
    }

  switch (c33_get_data_area (decl))
    {
    case DATA_AREA_ZDA:
      switch_to_section (zbss_section);
      break;

    case DATA_AREA_SDA:
      switch_to_section (sbss_section);
      break;

    case DATA_AREA_TDA:
      switch_to_section (tdata_section);
      break;

    default:
      switch_to_section (bss_section);
      break;
    }

  c33_output_zeros (file, decl, name, size, align);
}

/* Called via the macro ASM_OUTPUT_DECL_COMMON */
void
c33_output_common (FILE * file,
                    tree decl,
                    const char * name,
                    unsigned HOST_WIDE_INT size,
                    int align)
{
  if (decl == NULL_TREE)
    {
      fprintf (file, "%s", COMMON_ASM_OP);
    }
  else
    {
      switch (c33_get_data_area (decl))
	{
	case DATA_AREA_ZDA:
	  fprintf (file, "%s", ZCOMMON_ASM_OP);
	  break;

	case DATA_AREA_SDA:
	  fprintf (file, "%s", SCOMMON_ASM_OP);
	  break;

	case DATA_AREA_TDA:
	  fprintf (file, "%s", TCOMMON_ASM_OP);
	  break;

	default:
	  fprintf (file, "%s", COMMON_ASM_OP);
	  break;
	}
    }

  assemble_name (file, name);
  fprintf (file, "," HOST_WIDE_INT_PRINT_UNSIGNED ",%u\n", size,
	   align / BITS_PER_UNIT);
}

/* Called via the macro ASM_OUTPUT_DECL_LOCAL */
void
c33_output_local (FILE * file,
                   tree decl,
                   const char * name,
                   unsigned HOST_WIDE_INT size,
                   int align)
{
  if (c33_large_data_p (decl))
    {
      switch_to_section (get_named_section (decl, ".lbss", 0));
      c33_output_zeros (file, decl, name, size, align);
      return;
    }

  fprintf (file, "%s", LOCAL_ASM_OP);
  assemble_name (file, name);
  fprintf (file, "\n");

  ASM_OUTPUT_ALIGNED_DECL_COMMON (file, decl, name, size, align);
}

/* Add data area to the given declaration if a ghs data area pragma is
   currently in effect (#pragma ghs startXXX/endXXX).  */
static void
c33_insert_attributes (tree decl, tree * attr_ptr ATTRIBUTE_UNUSED )
{
  /* The V850 original also took CONST_DECLs here, but those are
     enumerators, with no storage and so no data area or section; asking a
     C++ enumerator with an attribute for its section crashes.  */
  if (data_area_stack
      && data_area_stack->data_area
      && current_function_decl == NULL_TREE
      && VAR_P (decl)
      && c33_get_data_area (decl) == DATA_AREA_NORMAL)
    c33_set_data_area (decl, data_area_stack->data_area);

  /* Initialize the default names of the c33 specific sections,
     if this has not been done before.  */

  if (GHS_default_section_names [(int) GHS_SECTION_KIND_SDATA] == NULL)
    {
      GHS_default_section_names [(int) GHS_SECTION_KIND_SDATA]
	= ".sdata";

      GHS_default_section_names [(int) GHS_SECTION_KIND_ROSDATA]
	= ".rosdata";

      GHS_default_section_names [(int) GHS_SECTION_KIND_TDATA]
	= ".tdata";

      GHS_default_section_names [(int) GHS_SECTION_KIND_ZDATA]
	= ".zdata";

      GHS_default_section_names [(int) GHS_SECTION_KIND_ROZDATA]
	= ".rozdata";
    }

  if (current_function_decl == NULL_TREE
      && (VAR_P (decl) || TREE_CODE (decl) == FUNCTION_DECL)
      && (!DECL_EXTERNAL (decl) || DECL_INITIAL (decl))
      && !DECL_SECTION_NAME (decl))
    {
      enum GHS_section_kind kind = GHS_SECTION_KIND_DEFAULT;
      const char * chosen_section;

      if (TREE_CODE (decl) == FUNCTION_DECL)
	kind = GHS_SECTION_KIND_TEXT;
      else
	{
	  /* First choose a section kind based on the data area of the decl.  */
	  switch (c33_get_data_area (decl))
	    {
	    default:
	      gcc_unreachable ();

	    case DATA_AREA_SDA:
	      kind = ((TREE_READONLY (decl))
		      ? GHS_SECTION_KIND_ROSDATA
		      : GHS_SECTION_KIND_SDATA);
	      break;

	    case DATA_AREA_TDA:
	      kind = GHS_SECTION_KIND_TDATA;
	      break;

	    case DATA_AREA_ZDA:
	      kind = ((TREE_READONLY (decl))
		      ? GHS_SECTION_KIND_ROZDATA
		      : GHS_SECTION_KIND_ZDATA);
	      break;

	    case DATA_AREA_NORMAL:		 /* default data area */
	      if (TREE_READONLY (decl))
		kind = GHS_SECTION_KIND_RODATA;
	      else if (DECL_INITIAL (decl))
		kind = GHS_SECTION_KIND_DATA;
	      else
		kind = GHS_SECTION_KIND_BSS;
	    }
	}

      /* Now, if the section kind has been explicitly renamed,
         then attach a section attribute.  */
      chosen_section = GHS_current_section_names [(int) kind];

      /* Otherwise, if this kind of section needs an explicit section
         attribute, then also attach one.  */
      if (chosen_section == NULL)
        chosen_section = GHS_default_section_names [(int) kind];

      if (chosen_section)
	{
	  /* Only set the section name if specified by a pragma, because
	     otherwise it will force those variables to get allocated storage
	     in this module, rather than by the linker.  */
	  set_decl_section_name (decl, chosen_section);
	}
    }
}

/* Construct a DISPOSE instruction that is the equivalent of
   the given RTX.  We have already verified that this should
   be possible.  */


/* Construct a PREPARE instruction that is the equivalent of
   the given RTL.  We have already verified that this should
   be possible.  */


/* Return an RTX indicating where the return address to the
   calling function can be found.  */

rtx
c33_return_addr (int count)
{
  if (count != 0)
    return const0_rtx;

  /* call pushes the return address onto the stack (core manual 2.4.4), so
     there is no register holding it -- it sits just above the frame.  */
  return gen_rtx_MEM (Pmode, plus_constant (Pmode, arg_pointer_rtx, -4));
}

/* Implement PROFILE_HOOK: call _mcount with the return address.  */

void
c33_profile_hook (void)
{
  rtx ra = copy_to_mode_reg (Pmode, c33_return_addr (0));
  emit_library_call (gen_rtx_SYMBOL_REF (Pmode, "_mcount"), LCT_NORMAL,
		     VOIDmode, ra, Pmode);
}

/* Implement TARGET_ASM_INIT_SECTIONS.  */

static void
c33_asm_init_sections (void)
{
  rosdata_section
    = get_unnamed_section (0, output_section_asm_op,
			   "\t.section .rosdata,\"a\"");

  rozdata_section
    = get_unnamed_section (0, output_section_asm_op,
			   "\t.section .rozdata,\"a\"");

  tdata_section
    = get_unnamed_section (SECTION_WRITE, output_section_asm_op,
			   "\t.section .tdata,\"aw\"");

  zdata_section
    = get_unnamed_section (SECTION_WRITE, output_section_asm_op,
			   "\t.section .zdata,\"aw\"");

  zbss_section
    = get_unnamed_section (SECTION_WRITE | SECTION_BSS,
			   output_section_asm_op,
			   "\t.section .zbss,\"aw\"");
}

/* The large data section for DECL, a variable c33_large_data_p accepts:
   .ldata, .ldata.rel, .ldata.rel.local or .lbss, followed by SUFFIX.  */

static const char *
c33_large_data_section_name (tree decl, int reloc, const char *suffix)
{
  const char *prefix;

  switch (categorize_decl_for_section (decl, reloc))
    {
    case SECCAT_BSS:
      prefix = ".lbss";
      break;
    case SECCAT_DATA_REL:
      prefix = ".ldata.rel";
      break;
    case SECCAT_DATA_REL_LOCAL:
      prefix = ".ldata.rel.local";
      break;
    default:
      prefix = ".ldata";
      break;
    }
  return ggc_strdup (ACONCAT ((prefix, suffix, NULL)));
}

static section *
c33_select_section (tree exp,
                     int reloc,
                     unsigned HOST_WIDE_INT align)
{
  if (c33_large_data_p (exp))
    return get_named_section (exp,
			      c33_large_data_section_name (exp, reloc, ""),
			      reloc);

  if (TREE_CODE (exp) == VAR_DECL)
    {
      int is_const;
      if (!TREE_READONLY (exp)
	  || !DECL_INITIAL (exp)
	  || (DECL_INITIAL (exp) != error_mark_node
	      && !TREE_CONSTANT (DECL_INITIAL (exp))))
        is_const = FALSE;
      else
        is_const = TRUE;

      switch (c33_get_data_area (exp))
        {
        case DATA_AREA_ZDA:
	  return is_const ? rozdata_section : zdata_section;

        case DATA_AREA_TDA:
	  return tdata_section;

        case DATA_AREA_SDA:
	  return is_const ? rosdata_section : sdata_section;

        default:
	  /* Preserve the generic ELF section selection for ordinary data.
	     Besides choosing .data versus .rodata, it creates mergeable
	     .rodata.cstN and .rodata.strN sections where appropriate.  */
	  return default_elf_select_section (exp, reloc, align);
        }
    }
  return default_elf_select_section (exp, reloc, align);
}

/* Implement TARGET_ASM_UNIQUE_SECTION: -fdata-sections puts each large
   variable in a separate section, .ldata.NAME or .lbss.NAME.  */

static void
c33_unique_section (tree decl, int reloc)
{
  if (c33_large_data_p (decl))
    {
      const char *name = IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl));
      name = targetm.strip_name_encoding (name);
      set_decl_section_name (decl,
			     c33_large_data_section_name
			       (decl, reloc, ACONCAT ((".", name, NULL))));
      return;
    }
  default_unique_section (decl, reloc);
}

/* Implement TARGET_SECTION_TYPE_FLAGS: .lbss is zero-initialized, so it
   is @nobits.  */

static unsigned int
c33_section_type_flags (tree decl, const char *name, int reloc)
{
  unsigned int flags = default_section_type_flags (decl, name, reloc);

  if (streq (name, ".lbss") || startswith (name, ".lbss."))
    {
      flags |= SECTION_BSS;
      flags &= ~SECTION_NOTYPE;
    }
  return flags;
}

/* Worker function for TARGET_FUNCTION_VALUE_REGNO_P.  */

static bool
c33_function_value_regno_p (const unsigned int regno)
{
  return regno == RV_REGNUM || (TARGET_C33_MMU && regno == FIRST_FP_REGNUM);
}

/* Worker function for TARGET_SCALAR_MODE_SUPPORTED_P: TFmode too, IEEE
   quad precision in software (libgcc's soft-fp), which gives the C front
   end _Float128 and libgccjit the type Rust's f128 needs.  */

static bool
c33_scalar_mode_supported_p (scalar_mode mode)
{
  if (mode == TFmode)
    return true;
  return default_scalar_mode_supported_p (mode);
}

/* Worker function for TARGET_RETURN_IN_MEMORY.  */

static bool
c33_return_in_memory (const_tree type, const_tree fntype ATTRIBUTE_UNUSED)
{
  /* Return values > 8 bytes in length in memory.  */
  return int_size_in_bytes (type) > 8 || c33_memory_aggregate_p (TYPE_MODE (type), type);
}

/* Worker function for TARGET_FUNCTION_VALUE.  */

static rtx
c33_function_value (const_tree valtype,
                    const_tree fn_decl_or_type ATTRIBUTE_UNUSED,
                    bool outgoing ATTRIBUTE_UNUSED)
{
  machine_mode mode = TYPE_MODE (valtype);
  return gen_rtx_REG (mode, c33_fp_argument_p (mode) ? FIRST_FP_REGNUM
						    : RV_REGNUM);
}

/* We can turn calls into sibling calls.  The sibling-call expanders preserve
   an indirect destination in caller-clobbered %r14 before dismantling the
   current frame.  */

static bool
c33_function_ok_for_sibcall (tree decl, tree)
{
  /* -mfdpic and the C33 Linux ELF ABI: a callee in another module returns
     with its own %r15, and our caller, which may be in this module, would
     not restore it.  */
  if (TARGET_MODULE_DP
      && (decl == NULL_TREE || !targetm.binds_local_p (decl)))
    return false;
  return !c33_interrupt_function_p (current_function_decl);
}

/* C++ thunks: adjust `this' and jump to FUNCTION, leaving every other
   argument register as the caller set it -- %r5 included, which describes
   a variadic call's stack arguments -- so a thunk works for any function,
   variadic ones too.  `this' is the first argument, after the hidden
   return-slot pointer when there is one.  Under -mfdpic the jump keeps
   %r15, so FUNCTION must be in this module, as for a sibling call.  */

static bool
c33_can_output_mi_thunk (const_tree, HOST_WIDE_INT, HOST_WIDE_INT,
			 const_tree function)
{
  return !(TARGET_MODULE_DP && !targetm.binds_local_p (function));
}

static void
c33_add_constant (FILE *file, const char *reg, HOST_WIDE_INT value)
{
  if (value > 0)
    fprintf (file, "\txadd\t%s," HOST_WIDE_INT_PRINT_DEC "\n", reg, value);
  else if (value < 0)
    fprintf (file, "\txsub\t%s," HOST_WIDE_INT_PRINT_DEC "\n", reg, -value);
}

static void
c33_output_mi_thunk (FILE *file, tree thunk, HOST_WIDE_INT delta,
		     HOST_WIDE_INT vcall_offset, tree function)
{
  const char *name = IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (thunk));
  const char *self
    = reg_names[aggregate_value_p (TREE_TYPE (TREE_TYPE (function)),
				   function) ? 7 : 6];

  assemble_start_function (thunk, name);
  /* final_start_function and final_end_function emit the thunk's line
     number and CFI. The thunk leaves %sp as it was on entry.  */
  final_start_function (emit_barrier (), file, 1);
  c33_add_constant (file, self, delta);
  if (vcall_offset)
    {
      /* this += *(*this + vcall_offset), through scratch %r10.  */
      fprintf (file, "\tld.w\t%%r10,[%s]\n", self);
      c33_add_constant (file, "%r10", vcall_offset);
      fprintf (file, "\tld.w\t%%r10,[%%r10]\n\tadd\t%s,%%r10\n", self);
    }
  fputs ("\txjp\t", file);
  assemble_name (file, XSTR (XEXP (DECL_RTL (function), 0), 0));
  fputc ('\n', file);
  final_end_function ();
  assemble_end_function (thunk, name);
}

/* -mfdpic: the constant pool, initialised data and the unwind tables hold
   the address of a function's canonical descriptor wherever C asks for a
   function's address, as on SH.  */

/* -mfdpic: the functions the unwind tables reach through a DW.ref word --
   personality routines.  dwarf2asm writes that word with a SYMBOL_REF of
   its own, which does not say it names a function, and the word must hold
   the function's descriptor: so the name is noted when the tables ask for
   the word (ASM_MAYBE_OUTPUT_ENCODED_ADDR_RTX).  */
static hash_set<nofree_string_hash> *c33_eh_functions;

void
c33_note_eh_function (rtx x)
{
  if (!c33_eh_functions)
    c33_eh_functions = new hash_set<nofree_string_hash>;
  if (!c33_eh_functions->contains (XSTR (x, 0)))
    c33_eh_functions->add (xstrdup (XSTR (x, 0)));
}

static bool
c33_assemble_integer (rtx x, unsigned int size, int aligned_p)
{
  rtx u = GET_CODE (x) == CONST ? XEXP (x, 0) : x;
  /* An offset into a TLS object, s.c for s, is folded into the constant
     as (plus (unspec) N); the relocation carries N as its addend.  */
  HOST_WIDE_INT addend = 0;
  if (GET_CODE (u) == PLUS && CONST_INT_P (XEXP (u, 1)))
    {
      addend = INTVAL (XEXP (u, 1));
      u = XEXP (u, 0);
    }
  if (GET_CODE (u) == UNSPEC
      && (XINT (u, 1) == UNSPEC_TLS_LE
          || XINT (u, 1) == UNSPEC_TLS_IE
          || XINT (u, 1) == UNSPEC_TLS_GD
          || XINT (u, 1) == UNSPEC_TLS_LD
          || XINT (u, 1) == UNSPEC_TLS_DTPREL))
    {
      int code = XINT (u, 1);
      bool pair = code == UNSPEC_TLS_GD || code == UNSPEC_TLS_LD;
      gcc_assert (size == (pair ? 8 : 4) && (!pair || addend == 0));
      rtx sym = plus_constant (Pmode, XVECEXP (u, 0, 0), addend);
      const char *prefix = code == UNSPEC_TLS_LE ? "tlsle"
                           : code == UNSPEC_TLS_IE ? "tlsie"
                           : code == UNSPEC_TLS_DTPREL ? "tlsoff" : "tlsmod";
      fprintf (asm_out_file, "\t.long\t%s(", prefix);
      output_addr_const (asm_out_file, sym);
      fputs (")\n", asm_out_file);
      if (code == UNSPEC_TLS_LD)
        fputs ("\t.long\t0\n", asm_out_file);
      else if (code == UNSPEC_TLS_GD)
        {
          fputs ("\t.long\ttlsoff(", asm_out_file);
          output_addr_const (asm_out_file, XVECEXP (u, 0, 0));
          fputs (")\n", asm_out_file);
        }
      return true;
    }
  if (TARGET_FDPIC
      && size == UNITS_PER_WORD
      && GET_CODE (x) == SYMBOL_REF
      && (SYMBOL_REF_FUNCTION_P (x)
	  || (c33_eh_functions && c33_eh_functions->contains (XSTR (x, 0)))))
    {
      fputs ("\t.long\tfuncdesc(", asm_out_file);
      output_addr_const (asm_out_file, x);
      fputs (")\n", asm_out_file);
      return true;
    }
  return default_assemble_integer (x, size, aligned_p);
}

/* -mfdpic: the constructor and destructor tables hold entry points, not
   descriptors: musl's startup code and ld.so call each with the module's
   own %r15, as ARM FDPIC's tables and crtstuff.c's entries have it.  */

static void
c33_fdpic_cdtor (rtx symbol, int priority, bool is_ctor)
{
  char buf[18];
  section *s;

  if (priority != DEFAULT_INIT_PRIORITY)
    {
      sprintf (buf, "%s.%.5u", is_ctor ? ".init_array" : ".fini_array",
	       priority);
      s = get_section (buf, SECTION_WRITE | SECTION_NOTYPE, NULL_TREE);
    }
  else
    s = get_section (is_ctor ? ".init_array" : ".fini_array",
		     SECTION_WRITE | SECTION_NOTYPE, NULL_TREE);
  switch_to_section (s);
  assemble_align (POINTER_SIZE);
  fputs ("\t.long\t", asm_out_file);
  output_addr_const (asm_out_file, symbol);
  fputc ('\n', asm_out_file);
}

/* Without -mfdpic, what target-def.h would have chosen.  */
#if defined (USE_INITFINI_ARRAY)
# define C33_DEFAULT_CTOR default_elf_init_array_asm_out_constructor
# define C33_DEFAULT_DTOR default_elf_fini_array_asm_out_destructor
#elif defined (CTORS_SECTION_ASM_OP)
# define C33_DEFAULT_CTOR default_ctor_section_asm_out_constructor
# define C33_DEFAULT_DTOR default_dtor_section_asm_out_destructor
#else
# define C33_DEFAULT_CTOR default_named_section_asm_out_constructor
# define C33_DEFAULT_DTOR default_named_section_asm_out_destructor
#endif

static void
c33_asm_constructor (rtx symbol, int priority)
{
  if (TARGET_FDPIC)
    c33_fdpic_cdtor (symbol, priority, true);
  else
    C33_DEFAULT_CTOR (symbol, priority);
}

static void
c33_asm_destructor (rtx symbol, int priority)
{
  if (TARGET_FDPIC)
    c33_fdpic_cdtor (symbol, priority, false);
  else
    C33_DEFAULT_DTOR (symbol, priority);
}

/* -mfdpic and the C33 Linux ELF ABI: expand a call that may reach another
   module, and return true;
   return false for a call the ordinary patterns can make, to a function
   this module defines and nothing preempts.  RETVAL is the value's
   register, or null.  */

bool
c33_fdpic_expand_call (rtx retval, rtx mem, rtx nargs)
{
  rtx addr = XEXP (mem, 0);
  rtx saved;

  if (GET_CODE (addr) == SYMBOL_REF && SYMBOL_REF_LOCAL_P (addr))
    return false;

  saved = get_hard_reg_initial_val (SImode, 15);
  if (GET_CODE (addr) == SYMBOL_REF)
    emit_call_insn (retval
		    ? gen_call_value_fdpic (retval, addr, nargs, saved)
		    : gen_call_fdpic (addr, nargs, saved));
  else
    {
      addr = force_reg (SImode, addr);
      if (TARGET_ENTRY_DP)
	emit_call_insn (retval
			? gen_call_value_entry_dp_indirect (retval, addr,
							    nargs, saved)
			: gen_call_entry_dp_indirect (addr, nargs, saved));
      else
	emit_call_insn (retval
			? gen_call_value_fdpic_indirect (retval, addr, nargs,
							 saved)
			: gen_call_fdpic_indirect (addr, nargs, saved));
    }
  return true;
}

/* -mfdpic and the C33 Linux ELF ABI: set %r15 back to this function's, at
   a place control reaches
   from other code: a landing pad or a nonlocal goto's receiver.  */

void
c33_fdpic_restore_r15 (void)
{
  rtx r15 = gen_rtx_REG (SImode, 15);

  emit_move_insn (r15, get_hard_reg_initial_val (SImode, 15));
  emit_use (r15);
  emit_insn (gen_blockage ());
}

/* Expand a double-word add or subtract, OPERANDS, with GEN, whose operands
   are the low and then the high words of the result and of both sources.  */

void
c33_expand_dword_addsub (rtx *operands,
			 rtx (*gen) (rtx, rtx, rtx, rtx, rtx, rtx))
{
  rtx lo[3], hi[3];

  for (int i = 1; i < 3; i++)
    {
      lo[i] = force_reg (SImode, simplify_gen_subreg (SImode, operands[i],
						      DImode, 0));
      hi[i] = force_reg (SImode, simplify_gen_subreg (SImode, operands[i],
						      DImode, UNITS_PER_WORD));
    }
  lo[0] = gen_reg_rtx (SImode);
  hi[0] = gen_reg_rtx (SImode);
  emit_insn (gen (lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]));
  /* With the clobber, both words count as written in the later passes.  */
  emit_clobber (operands[0]);
  emit_move_insn (gen_lowpart (SImode, operands[0]), lo[0]);
  emit_move_insn (gen_highpart (SImode, operands[0]), hi[0]);
}

/* The C33 Linux ELF ABI: whether the current function reaches %r15, which
   is then computed at entry.  Under -msep-data every symbolic address an
   instruction loads is reached through %r15, and a call that may enter
   another module restores it.  The targets of jumps and direct calls are
   PC-relative.  */

static bool
c33_insn_uses_dp (rtx_insn *insn)
{
  if (!NONDEBUG_INSN_P (insn))
    return false;
  rtx pat = PATTERN (insn);
  /* A branch or a call with the insn of its delay slot.  The label of the
     branch is no reason to compute %r15, so each is examined alone.  */
  if (rtx_sequence *seq = dyn_cast <rtx_sequence *> (pat))
    {
      for (int i = 0; i < seq->len (); i++)
	if (c33_insn_uses_dp (seq->insn (i)))
	  return true;
      return false;
    }
  if (JUMP_P (insn))
    return reg_mentioned_p (gen_rtx_REG (SImode, C33_DP_REGNUM), pat);
  subrtx_iterator::array_type array;
  FOR_EACH_SUBRTX (iter, array, pat, ALL)
    {
      const_rtx x = *iter;
      if (REG_P (x) && REGNO (x) == C33_DP_REGNUM)
	return true;
      if (GET_CODE (x) == CALL)
	{
	  /* Only the call's address, whose symbol is reached
	     PC-relative.  */
	  iter.skip_subrtxes ();
	  if (REG_P (XEXP (XEXP (x, 0), 0))
	      && REGNO (XEXP (XEXP (x, 0), 0)) == C33_DP_REGNUM)
	    return true;
	  continue;
	}
      if (GET_CODE (x) == SYMBOL_REF || GET_CODE (x) == LABEL_REF)
	return true;
    }
  return false;
}

static bool
c33_function_uses_dp (void)
{
  for (rtx_insn *insn = get_insns (); insn; insn = NEXT_INSN (insn))
    if (c33_insn_uses_dp (insn))
      return true;
  return false;
}

/* Implement TARGET_ASM_FUNCTION_PROLOGUE.  Under the C33 Linux ELF ABI a
   function that reaches %r15 starts by computing it.  A %pc read in the
   delay slot of jp.d gives the address of the word after the slot, and the
   word holds __dp's offset from there.  The function is aligned to 4 bytes
   (FUNCTION_BOUNDARY), which aligns the word.  %r14 is call-clobbered and
   is never an argument register.  */

static void
c33_output_function_prologue (FILE *file)
{
  if (!TARGET_ENTRY_DP || !c33_function_uses_dp ())
    return;
  fputs ("\tjp.d\t.+8\n"
	 "\tld.w\t%r14,%pc\n"
	 "\t.long\t__dp-.\n"
	 "\tld.w\t%r15,[%r14]\n"
	 "\tadd\t%r15,%r14\n", file);
}

/* Implement TARGET_LIBCALL_VALUE.  */

static rtx
c33_libcall_value (machine_mode mode,
		    const_rtx func ATTRIBUTE_UNUSED)
{
  return gen_rtx_REG (mode, c33_fp_argument_p (mode) ? FIRST_FP_REGNUM
						    : RV_REGNUM);
}


/* Worker function for TARGET_CAN_ELIMINATE.  */

static bool
c33_can_eliminate (const int from ATTRIBUTE_UNUSED, const int to)
{
  return (to == STACK_POINTER_REGNUM ? ! frame_pointer_needed : true);
}

/* Worker function for TARGET_CONDITIONAL_REGISTER_USAGE: %r2 is
   call-saved and %r5 call-clobbered, both ordinary registers.  */

static void
c33_conditional_register_usage (void)
{
  fixed_regs[2] = 0;  call_used_regs[2] = 0;
  fixed_regs[5] = 0;  call_used_regs[5] = 1;
  if (!TARGET_C33_MMU)
    for (int r = FIRST_FP_REGNUM; r < FIRST_PSEUDO_REGISTER; ++r)
      {
	fixed_regs[r] = call_used_regs[r] = 1;
	reg_names[r] = "";
      }
}

/* Worker function for TARGET_ASM_TRAMPOLINE_TEMPLATE.

   A trampoline has to load two words that are only known once it has been
   built on the stack, so it needs its own address.  The PE manual's leaf
   subroutine example supplies the intended sequence: ld.w %rd,%pc reads
   the following address when used in a delayed slot.  Jumping to that same
   following address makes the pair a position-independent PC read without
   touching the caller's stack.

   %r14 is scratch: call-clobbered, never an argument register, and
   overwritten by the callee's __dp prologue in any case. The static chain
   goes in %r13.

	 0  jp.d  .+4
	 2  ld.w  %r14,%pc	 %r14 = trampoline + 4
	 4  xld.w %r13,[%r14+12] = trampoline + 16, the static chain
	 8  xld.w %r14,[%r14+16] = trampoline + 20, the function
	12  jp    %r14
	14  .short 0		 alignment padding
	16  .long 0		 patched by c33_trampoline_init
	20  .long 0

   which is TRAMPOLINE_SIZE (24) bytes exactly.  */

static void
c33_asm_trampoline_template (FILE *f)
{
  fprintf (f, "\tjp.d\t.+4\n");
  fprintf (f, "\tld.w\t%%r14,%%pc\n");
  fprintf (f, "\txld.w\t%%r%d,[%%r14+12]\n", STATIC_CHAIN_REGNUM);
  fprintf (f, "\txld.w\t%%r14,[%%r14+16]\n");
  fprintf (f, "\tjp\t%%r14\n");
  fprintf (f, "\t.short\t0\n");
  fprintf (f, "\t.long\t0\n");
  fprintf (f, "\t.long\t0\n");
}

/* Worker function for TARGET_TRAMPOLINE_INIT. On the extended core the
   trampoline is on an executable stack: GCC marks the object's
   .note.GNU-stack executable, and the linker sets PF_X on PT_GNU_STACK.  */

static void
c33_trampoline_init (rtx m_tramp, tree fndecl, rtx chain_value)
{
  rtx mem, fnaddr = XEXP (DECL_RTL (fndecl), 0);
  rtx addr = XEXP (m_tramp, 0);

  if (TARGET_FDPIC)
    sorry ("taking the address of a nested function with %<-mfdpic%>");

  emit_block_move (m_tramp, assemble_trampoline_template (),
		   GEN_INT (TRAMPOLINE_SIZE), BLOCK_OP_NORMAL);

  mem = adjust_address (m_tramp, SImode, 16);
  emit_move_insn (mem, chain_value);
  mem = adjust_address (m_tramp, SImode, 20);
  emit_move_insn (mem, fnaddr);

  maybe_emit_call_builtin___clear_cache (addr,
					 plus_constant (Pmode, addr,
							TRAMPOLINE_SIZE));
}

static int
c33_issue_rate (void)
{
  return (TARGET_C33E2_UP ? 2 : 1);
}

/* Implement TARGET_LEGITIMATE_CONSTANT_P.  */

static bool
c33_legitimate_constant_p (machine_mode mode ATTRIBUTE_UNUSED, rtx x)
{
  if (C33_NATIVE_TLS && c33_tls_operand_p (x))
    return false;
  /* Under -msep-data an address is never an immediate: emit_move_insn
     sends it to the constant pool, which is in the data segment.  */
  if (TARGET_SEP_DATA && c33_symbolic_p (x))
    return false;

  return (GET_CODE (x) == CONST_DOUBLE
	  || !(GET_CODE (x) == CONST
	       && GET_CODE (XEXP (x, 0)) == PLUS
	       && GET_CODE (XEXP (XEXP (x, 0), 0)) == SYMBOL_REF
	       && GET_CODE (XEXP (XEXP (x, 0), 1)) == CONST_INT
	       && !CONST_OK_FOR_K (INTVAL (XEXP (XEXP (x, 0), 1)))));
}

/* True if X is an address we can reach through the default data area.

   %r15 is preset by the startup code to __dp, the base of that area (the
   linker scripts define it).  A pair of ext prefixes carrying doff_hi/doff_lo
   then supplies a 26-bit displacement, so any symbol becomes reachable with a
   *single* memory instruction:

	ext doff_hi(g)
	ext doff_lo(g)
	ld.w %rd,[%r15]

   The alternative is to materialise the 32-bit address in a register and
   dereference that, which costs an extra instruction and a scratch register
   on every access.  -medda32 selects it; this is the default.

   Under -msep-data the text and data segments are placed independently, so
   only a symbol known to live in the data segment has a fixed displacement
   from %r15; see c33_sep_data_symbol_p.  */

bool
c33_dp_relative_address_p (rtx x)
{
  if (TARGET_EXT_32)
    return false;

  if (GET_CODE (x) == CONST)
    x = XEXP (x, 0);
  if (GET_CODE (x) == PLUS && CONST_INT_P (XEXP (x, 1)))
    {
      /* The displacement has 26 bits: an offset of 64 MB either way never
	 fits, wherever the symbol is.  Dead code indexes that far.  */
      HOST_WIDE_INT limit = HOST_WIDE_INT_1 << 26;

      if (!IN_RANGE (INTVAL (XEXP (x, 1)), 1 - limit, limit - 1))
	return false;
      x = XEXP (x, 0);
    }

  if (TARGET_SEP_DATA)
    return c33_sep_data_symbol_p (x);

  return GET_CODE (x) == SYMBOL_REF || GET_CODE (x) == LABEL_REF;
}

/* -msep-data: the program's text is shared by every process running it, so
   it may hold no absolute address; each process has its own data segment,
   with %r15 pointing at its start.

   True if SYM is in that data segment, so [%r15 + doff(SYM)] reaches it.
   The constant pool qualifies because c33_select_rtx_section puts all of it
   there.  So does any writable variable in a data or bss section.  Read-only
   variables, string literals, functions and labels are in the text segment
   and have no fixed displacement from %r15; their addresses are loaded from
   the constant pool instead (see movsi).

   A variable declared writable but defined read-only elsewhere would be
   mis-addressed.  The bFLT converter checks every doff relocation lands in
   the data segment, so that cannot pass silently.  */

bool
c33_sep_data_symbol_p (rtx sym)
{
  if (GET_CODE (sym) != SYMBOL_REF)
    return false;
  if (CONSTANT_POOL_ADDRESS_P (sym))
    return true;

  /* -mfdpic and the C33 Linux ELF ABI: %r15 is this module's.  A variable
     another module may define, or preempt, is reached through a word in the
     pool holding its address, which the dynamic linker fills in.  */
  if (TARGET_MODULE_DP && !SYMBOL_REF_LOCAL_P (sym))
    return false;

  /* A static variable defined by top-level asm (a ":" operand) is
     DECL_EXTERNAL, in a section not known here.  */
  tree decl = SYMBOL_REF_DECL (sym);
  if (decl == NULL_TREE
      || !VAR_P (decl)
      || TREE_READONLY (decl)
      || DECL_THREAD_LOCAL_P (decl)
      || (DECL_EXTERNAL (decl) && !TREE_PUBLIC (decl))
      || c33_large_data_p (decl))
    return false;

  /* A const object of a class with a constructor is in .rodata if the
     initializer is constant and in .data otherwise.  A declaration does
     not show which.  */
  if (DECL_EXTERNAL (decl)
      && TYPE_READONLY (strip_array_types (TREE_TYPE (decl))))
    return false;

  if (DECL_SECTION_NAME (decl))
    {
      const char *name = DECL_SECTION_NAME (decl);
      return (startswith (name, ".data")
	      || startswith (name, ".bss")
	      || startswith (name, ".sdata")
	      || startswith (name, ".sbss"));
    }
  return true;
}

/* True if X is or contains a symbolic address.  */

bool
c33_symbolic_p (rtx x)
{
  subrtx_iterator::array_type array;
  FOR_EACH_SUBRTX (iter, array, x, ALL)
    if (GET_CODE (*iter) == SYMBOL_REF || GET_CODE (*iter) == LABEL_REF)
      return true;
  return false;
}

/* Native ELF TLS on Linux.  Keep raw TLS symbols out of ordinary address
   pools: the pools below contain offsets or module/offset pairs, never
   process addresses.  Unlike a reserved TP register, the inline read changes
   no register allocation for functions that do not use TLS. */
bool
c33_tls_operand_p (rtx x)
{
  if (GET_CODE (x) == CONST)
    x = XEXP (x, 0);
  if (GET_CODE (x) == PLUS && CONST_INT_P (XEXP (x, 1)))
    x = XEXP (x, 0);
  return GET_CODE (x) == SYMBOL_REF && SYMBOL_REF_TLS_MODEL (x) != 0;
}

rtx
c33_thread_pointer (void)
{
  rtx tp = gen_reg_rtx (Pmode);
  emit_insn (gen_c33_read_thread_pointer (tp));
  return tp;
}

rtx
c33_tls_address (rtx x)
{
  rtx addend = const0_rtx;
  if (GET_CODE (x) == CONST)
    x = XEXP (x, 0);
  if (GET_CODE (x) == PLUS)
    {
      addend = XEXP (x, 1);
      x = XEXP (x, 0);
    }
  enum tls_model model = SYMBOL_REF_TLS_MODEL (x);
  gcc_assert (model != TLS_MODEL_NONE);
  rtx result;
  if (model == TLS_MODEL_LOCAL_EXEC || model == TLS_MODEL_INITIAL_EXEC)
    {
      int code = model == TLS_MODEL_LOCAL_EXEC ? UNSPEC_TLS_LE : UNSPEC_TLS_IE;
      rtx offset = gen_rtx_CONST (Pmode,
                      gen_rtx_UNSPEC (Pmode, gen_rtvec (1, x), code));
      offset = copy_to_mode_reg (Pmode, force_const_mem (Pmode, offset));
      rtx tp = c33_thread_pointer ();
      result = expand_simple_binop (Pmode, PLUS, tp, offset,
                                    NULL_RTX, 0, OPTAB_DIRECT);
    }
  else
    {
      /* All local-dynamic variables share the constant {this module, 0}
         lookup. GCC can combine/hoist the base call, then add local offsets. */
      bool ld = model == TLS_MODEL_LOCAL_DYNAMIC;
      if (ld)
        start_sequence ();
      rtx index = gen_rtx_CONST (DImode,
                    gen_rtx_UNSPEC (DImode, gen_rtvec (1, ld ? const0_rtx : x),
                                   ld ? UNSPEC_TLS_LD : UNSPEC_TLS_GD));
      rtx mem = force_const_mem (DImode, index);
      rtx arg = copy_to_mode_reg (Pmode, XEXP (mem, 0));
      result = emit_library_call_value (gen_rtx_SYMBOL_REF (Pmode, "__tls_get_addr"),
                                        NULL_RTX, LCT_CONST, Pmode, arg, Pmode);
      if (ld)
        {
          rtx_insn *insns = get_insns ();
          end_sequence ();
          rtx base = gen_reg_rtx (Pmode);
          emit_libcall_block (insns, base, result,
                              gen_rtx_UNSPEC (Pmode, gen_rtvec (1, const0_rtx),
                                              UNSPEC_TLS_LD));
          result = base;
          rtx offset = gen_rtx_CONST (Pmode,
                        gen_rtx_UNSPEC (Pmode, gen_rtvec (1, x), UNSPEC_TLS_DTPREL));
          offset = copy_to_mode_reg (Pmode, force_const_mem (Pmode, offset));
          result = expand_simple_binop (Pmode, PLUS, result, offset,
                                       NULL_RTX, 0, OPTAB_DIRECT);
        }
    }
  if (addend != const0_rtx)
    result = expand_simple_binop (Pmode, PLUS, result, addend,
                                  NULL_RTX, 0, OPTAB_DIRECT);
  return result;
}

/* Under -msep-data an address constant is a word of the constant pool, and
   the program's startup relocates that word by the segment the address lies
   in.  GCC forms addresses outside their object -- a loop's end, tmp + 288
   for a 240-byte tmp, or a base biased below the start -- that can lie
   outside every segment and so stay unrelocated.  True if X is such an
   address: it is the object's address from the pool plus the offset.  One
   past the end stays whole; a segment's relocation covers it.  */

bool
c33_sep_data_split_p (rtx x)
{
  rtx base, offset;
  HOST_WIDE_INT off;
  tree decl;

  if (!TARGET_SEP_DATA)
    return false;
  split_const (x, &base, &offset);
  if (offset == const0_rtx
      || (GET_CODE (base) != SYMBOL_REF && GET_CODE (base) != LABEL_REF))
    return false;
  off = INTVAL (offset);
  if (GET_CODE (base) == SYMBOL_REF && off > 0)
    {
      if (offset_within_block_p (base, off))
	return false;
      decl = SYMBOL_REF_DECL (base);
      if (decl && off == int_size_in_bytes (TREE_TYPE (decl)))
	return false;
    }
  return true;
}

/* The C33 Linux ELF ABI loads each module whole, text and data at fixed
   offsets from each other, so a symbol bound within the module lies at a
   link-time offset from %r15, which holds __dp. True if X, a symbol or a
   label with an optional offset, is one: its address is %r15 plus that
   offset (dp_address in c33.md), without a word in the constant pool or a
   dynamic relocation. A weak symbol this unit does not define may be
   undefined, and its address then zero, which an offset from %r15 cannot
   give, so it stays in the pool. Thread-local symbols have forms of their
   own.  */

bool
c33_dp_offset_address_p (rtx x)
{
  rtx base, offset;
  tree decl;

  if (!TARGET_ENTRY_DP)
    return false;
  split_const (x, &base, &offset);
  if (GET_CODE (base) == LABEL_REF)
    return true;
  if (GET_CODE (base) != SYMBOL_REF
      || !SYMBOL_REF_LOCAL_P (base)
      || SYMBOL_REF_TLS_MODEL (base) != TLS_MODEL_NONE)
    return false;
  decl = SYMBOL_REF_DECL (base);
  return !(decl && DECL_WEAK (decl) && DECL_EXTERNAL (decl));
}

/* Implement TARGET_DELEGITIMIZE_ADDRESS. The address dp_address computes,
   %r15 plus dpoff(X), is X, and is written as X in debug information.
   dpoff is only ever added to %r15, so the base is not checked: in
   var-tracking, cselib has replaced %r15 with a VALUE. The UNSPEC is
   in either operand, and is the first in the canonical order of
   call-site parameter values.  */

static rtx
c33_delegitimize_address (rtx orig_x)
{
  rtx x = delegitimize_mem_from_attrs (orig_x);
  rtx y = MEM_P (x) ? XEXP (x, 0) : x;

  if (GET_CODE (y) == PLUS)
    for (int i = 0; i < 2; i++)
      {
	rtx u = XEXP (y, i);
	if (GET_CODE (u) == UNSPEC && XINT (u, 1) == UNSPEC_DPOFF)
	  {
	    rtx addr = XVECEXP (u, 0, 0);
	    return MEM_P (x) ? replace_equiv_address_nv (x, addr) : addr;
	  }
      }
  return x;
}

/* Output dp_address: %r15 plus dpoff(X), whose three parts the two ext
   prefixes and the add's immediate carry.  */

const char *
c33_output_dp_address (rtx *operands)
{
  const char *reg = reg_names[REGNO (operands[0])];

  fprintf (asm_out_file, "\tld.w\t%s,%%r15\n\text\tdpoff_h(", reg);
  output_addr_const (asm_out_file, operands[1]);
  fputs (")\n\text\tdpoff_m(", asm_out_file);
  output_addr_const (asm_out_file, operands[1]);
  fprintf (asm_out_file, ")\n\tadd\t%s,dpoff_l(", reg);
  output_addr_const (asm_out_file, operands[1]);
  fputs (")\n", asm_out_file);
  return "";
}

static bool
c33_cannot_force_const_mem (machine_mode, rtx x)
{
  /* The second kind is the movsi expander's to build.  */
  return ((C33_NATIVE_TLS && c33_tls_operand_p (x))
	  || c33_sep_data_split_p (x));
}

static rtx
c33_legitimize_address (rtx x, rtx, machine_mode)
{
  return C33_NATIVE_TLS && c33_tls_operand_p (x) ? c33_tls_address (x) : x;
}

/* Helper function for `c33_legitimate_address_p'.  */

static bool
c33_reg_ok_for_base_p (const_rtx reg, bool strict_p)
{
  if (strict_p)
  {
    return REGNO_OK_FOR_BASE_P (REGNO (reg));
  } else {
    return true;
  }
}

/* Accept either REG or SUBREG where a register is valid.  */

static bool
c33_rtx_ok_for_base_p (const_rtx x, bool strict_p)
{
  return ((REG_P (x) && c33_reg_ok_for_base_p  (x, strict_p))
	  || (SUBREG_P (x) && REG_P (SUBREG_REG (x))
	      && c33_reg_ok_for_base_p (SUBREG_REG (x), strict_p)));
}

/* True when MEM is reachable by a single two-byte instruction: the
   [%rb] and [%rb]+ forms (core manual 5.5.3, 5.5.4).  Everything else
   needs at least one ext prefix, which matters in two places -- such a
   reference cannot go in a delay slot, because the ext would prefix the
   branch's own slot rather than the intended instruction, and its length
   attribute has to admit the wider encoding.  */

bool
c33_short_memory_p (rtx op)
{
  if (!MEM_P (op))
    return false;

  rtx addr = XEXP (op, 0);

  if (GET_CODE (addr) == POST_INC)
    addr = XEXP (addr, 0);

  /* %sp has [%sp] but is a system register: no post-increment form, and
     nothing in a delay slot should be touching it anyway.  */
  return ((REG_P (addr) || SUBREG_P (addr))
	  && !(REG_P (addr) && REGNO (addr) == STACK_POINTER_REGNUM));
}

/* True when MEM has one of the addresses accepted by the bit-operation
   encoding.  xbit accepts %r0-%r15 with a 26-bit unsigned constant
   displacement, or an absolute address, but has neither register-indexed,
   %sp nor post-increment forms.  */

bool
c33_bit_memory_p (rtx op)
{
  if (!MEM_P (op))
    return false;

  rtx addr = XEXP (op, 0);
  if (GET_CODE (addr) == POST_INC)
    return false;

  if (GET_CODE (addr) == PLUS)
    {
      rtx offset = XEXP (addr, 1);
      if (!CONST_INT_P (offset)
	  || INTVAL (offset) < 0
	  || INTVAL (offset) >= (HOST_WIDE_INT) 1 << 26)
	return false;
      addr = XEXP (addr, 0);
    }

  if (SUBREG_P (addr))
    addr = SUBREG_REG (addr);

  if (REG_P (addr))
    return REGNO (addr) != STACK_POINTER_REGNUM;

  return CONSTANT_ADDRESS_P (addr);
}

/* Implement TARGET_LEGITIMATE_ADDRESS_P.  */

static bool
c33_legitimate_address_p (machine_mode mode, rtx x, bool strict_p,
			   addr_space_t as ATTRIBUTE_UNUSED,
			   code_helper = ERROR_MARK)
{
  gcc_assert (ADDR_SPACE_GENERIC_P (as));
  if (C33_NATIVE_TLS && c33_tls_operand_p (x))
    return false;

  /* [%rb] and [%sp] -- plain register indirect (core manual 5.5.3).  */
  if (c33_rtx_ok_for_base_p (x, strict_p))
    return true;

  /* [%rb]+ -- register indirect with post-increment (5.5.4).  Unlike plain
     register indirect this form takes a *general* register only: %sp is
     system register 1 and there is no "ld.w [%sp]+,%rs" encoding.  Without
     this check auto-inc-dec is free to build one, since %sp is in
     BASE_REG_CLASS for the sake of [%sp] and [%sp+imm6].  */
  if (GET_CODE (x) == POST_INC
      /* Double post-increment requires the single vld.d/vst.d transfer.  */
      && (!TARGET_C33_MMU || GET_MODE_SIZE (mode) <= 4 || mode == DFmode)
      && c33_rtx_ok_for_base_p (XEXP (x, 0), strict_p)
      && !(REG_P (XEXP (x, 0))
	   && REGNO (XEXP (x, 0)) == STACK_POINTER_REGNUM))
    return true;

  /* base + displacement.  Unextended this only exists as [%sp+imm6], where
     imm6 is scaled by the transfer size (5.5.5); with one or two ext
     prefixes any base gets a 13- or 26-bit unsigned displacement (5.6.2).
     Since the assembler synthesises the ext prefixes for us, accept any
     constant that fits 26 bits, and require natural alignment where an
     access does.  */
  if (GET_CODE (x) == PLUS
      && c33_rtx_ok_for_base_p (XEXP (x, 0), strict_p)
      && CONST_INT_P (XEXP (x, 1)))
    {
      HOST_WIDE_INT off = INTVAL (XEXP (x, 1));
      unsigned size = GET_MODE_SIZE (mode);

      /* A post-incremented cursor can still address the preceding value
	 directly with vld or vst.  */
      if (off < 0)
	return (TARGET_C33_MMU && (mode == SFmode || mode == DFmode)
		&& off >= (rtx_equal_p (XEXP (x, 0), stack_pointer_rtx)
			   ? -4096 : -2048));
      if (off >= (HOST_WIDE_INT) 1 << 26)
	return false;
      if (STRICT_ALIGNMENT && size == 2 && (off & 1) != 0)
	return false;
      if (STRICT_ALIGNMENT && size >= 4 && (off & 3) != 0)
	return false;
      return true;
    }

  /* A symbol reached through the default data area.  */
  if (c33_dp_relative_address_p (x))
    return true;

  /* An absolute address, materialised by the assembler as an xld.w of the
     symbol (the R_C33_H/M/L triple).  Not a bare number: the C33 has no
     absolute addressing mode, and the assembler reads "[1234]" as the
     immediate 1234.  The V850 original printed one as [r0+1234], right
     where r0 is always zero and here a read of callee-saved %r0.  */
  if (CONSTANT_ADDRESS_P (x) && !CONST_INT_P (x))
    return true;

  return false;
}

static int
c33_memory_move_cost (machine_mode mode,
		       reg_class_t reg_class ATTRIBUTE_UNUSED,
		       bool in)
{
  switch (GET_MODE_SIZE (mode))
    {
    case 0:
      return in ? 24 : 8;
    case 1:
    case 2:
    case 3:
    case 4:
      return in ? 6 : 2;
    default:
      return (GET_MODE_SIZE (mode) / 2) * (in ? 3 : 1);
    }
}

int
c33_adjust_insn_length (rtx_insn *insn, int length)
{
  if (TARGET_C33E3V5_UP)
    {
      if (CALL_P (insn))
	{
	  if (TARGET_LONG_CALLS)
	    {
	      /* call_internal_long, call_value_internal_long.  */
	      if (length == 8)
		length = 4;
	      if (length == 16)
		length = 10;
	    }
	  else
	    {
	      /* call_internal_short, call_value_internal_short.  */
	      if (length == 8)
		length = 4;
	    }
	}
    }
  return length;
}

/* C33 specific attributes.  */

TARGET_GNU_ATTRIBUTES (c33_attribute_table,
{
  /* { name, min_len, max_len, decl_req, type_req, fn_type_req,
       affects_type_identity, handler, exclude } */
  { "interrupt_handler", 0, 0, true,  false, false, false,
    c33_handle_interrupt_attribute, NULL },
  { "interrupt",         0, 0, true,  false, false, false,
    c33_handle_interrupt_attribute, NULL },
  { "sda",               0, 0, true,  false, false, false,
    c33_handle_data_area_attribute, NULL },
  { "tda",               0, 0, true,  false, false, false,
    c33_handle_data_area_attribute, NULL },
  { "zda",               0, 0, true,  false, false, false,
    c33_handle_data_area_attribute, NULL }
});

static void
c33_option_override (void)
{
  /* -medda32 is the default (see c33-common.cc); -msep-data needs the
     data area, so it turns that off unless it was asked for by name.  */
  /* FDPIC code is -msep-data code, with more rules for calls.  */
  if (TARGET_FDPIC)
    {
      if (TARGET_C33_MMU)
	error ("%<-mfdpic%> is for the PE core; the extended core runs the "
	       "C33 Linux ELF ABI");
      target_flags |= MASK_SEP_DATA;
    }
  if (TARGET_SEP_DATA)
    {
      if (TARGET_EXT_32 && (global_options_set.x_target_flags & MASK_EXT_32))
	error ("%<-msep-data%> and %<-medda32%> are incompatible");
      target_flags &= ~MASK_EXT_32;
    }

  /* The first backend kept a frame pointer whenever exceptions were on.
     That stays for the setjmp/longjmp scheme the bare-metal compiler uses;
     table-driven unwinding (c33/linux.h) finds every frame from its CFI and
     needs no frame pointer, which would cost one of four callee-saved
     registers.  */
  if ((flag_exceptions || flag_non_call_exceptions) && !DWARF2_UNWIND_INFO)
    flag_omit_frame_pointer = 0;

  /* Compact 32-bit targets need enough budget to completely peel small
     fixed-trip loops before LIM can expose their store-motion candidates.  */
  SET_OPTION_IF_UNSET (&global_options, &global_options_set,
		       param_max_completely_peeled_insns, 300);

  /* Save the initial options in case the user does function specific
     options.  */
  target_option_default_node = target_option_current_node
    = build_target_option_node (&global_options, &global_options_set);
}

/* Implement TARGET_ASM_RELOC_RW_MASK.  -msep-data text is shared, so
   read-only data holding an address goes to .data.rel.ro, as for PIC: the
   same reasoning, a relocation the loader could not apply.  Jump tables hold
   offsets there instead, and stay in text.  */

static int
c33_reloc_rw_mask (void)
{
  return TARGET_SEP_DATA ? 3 : 0;
}

/* Give each imported address a single slot per link, just like a GOT
   entry.  varasm shares a constant across functions and the linker
   merges duplicates across translation units.  Leave local addresses,
   explicit assembler names, TLS and expressions in the function pool.  */
static bool
c33_share_pool_entry_p (machine_mode mode, const_rtx x)
{
  if (!TARGET_ENTRY_DP || mode != Pmode || GET_CODE (x) != SYMBOL_REF
      || SYMBOL_REF_LOCAL_P (x) || SYMBOL_REF_TLS_MODEL (x) != TLS_MODEL_NONE)
    return false;

  /* Two static weakrefs can have the same name and different targets.
     Only public declarations have the same identity in every object.  */
  tree decl = SYMBOL_REF_DECL (x);
  if (!decl || !TREE_PUBLIC (decl)
      || lookup_attribute ("weakref", DECL_ATTRIBUTES (decl)))
    return false;

  for (const char *p = XSTR (x, 0); *p; ++p)
    if (!ISALNUM (*p) && *p != '_' && *p != '.' && *p != '$')
      return false;
  return true;
}

/* Use the hidden group symbol instead of a local .LC label.  When ld
   discards a duplicate group, all references follow the retained copy.  */
void
c33_output_symbol_ref (FILE *file, rtx x)
{
  if (CONSTANT_POOL_ADDRESS_P (x)
      && c33_share_pool_entry_p (get_pool_mode (x), get_pool_constant (x)))
    fprintf (file, ".refptr.%s", XSTR (get_pool_constant (x), 0));
  else
    assemble_name (file, XSTR (x, 0));
}

bool
c33_output_shared_address (FILE *file, rtx x, machine_mode mode)
{
  if (!c33_share_pool_entry_p (mode, x))
    return false;

  const char *name = XSTR (x, 0);
  fprintf (file, "\t.pushsection\t.data.rel.ro.c33.%s,\"awG\",@progbits,"
           ".refptr.%s,comdat\n", name, name);
  fprintf (file, "\t.weak\t.refptr.%s\n\t.hidden\t.refptr.%s\n", name, name);
  fprintf (file, "\t.type\t.refptr.%s,@object\n\t.size\t.refptr.%s,4\n", name, name);
  fprintf (file, "\t.balign\t4\n.refptr.%s:\n", name);
  assemble_integer (x, 4, 32, 1);
  fputs ("\t.popsection\n", file);
  return true;
}

/* Implement TARGET_ASM_SELECT_RTX_SECTION.  -msep-data reaches the
   constant pool through %r15 (c33_sep_data_symbol_p), so every entry must
   be in the data segment, not just those carrying an address.  A
   function's pool goes with the function: into its COMDAT group, so that
   a duplicate the linker discards takes its pool along instead of leaving
   words that name discarded code, and into a section of its own under
   -ffunction-sections, for --gc-sections.  */

static section *
c33_select_rtx_section (machine_mode mode, rtx x,
			unsigned HOST_WIDE_INT align)
{
  if (!TARGET_SEP_DATA)
    return default_elf_select_rtx_section (mode, x, align);

  tree fn = current_function_decl;
  bool comdat = fn && DECL_COMDAT_GROUP (fn) && HAVE_COMDAT_GROUP;

  if (fn && (comdat || flag_function_sections))
    {
      const char *name
	= targetm.strip_name_encoding (IDENTIFIER_POINTER
				       (DECL_ASSEMBLER_NAME (fn)));

      return get_section (ACONCAT ((".data.rel.local.", name, NULL)),
			  SECTION_WRITE | (comdat ? SECTION_LINKONCE : 0),
			  fn);
    }
  return data_section;
}

const char *
c33_gen_movdi (rtx * operands)
{
  if (REG_P (operands[0]))
    {
      if (REG_P (operands[1]))
	{
	  if (REGNO (operands[0]) == (REGNO (operands[1]) - 1))
	    return "mov %1, %0; mov %R1, %R0";

	  return "mov %R1, %R0; mov %1, %0";
	}

      if (MEM_P (operands[1]))
	{
	  if (REGNO (operands[0]) & 1)
	    /* Use two load word instructions to synthesise a load double.  */
	    return "ld.w %1, %0 ; ld.w %R1, %R0" ;

	  return "ld.dw %1, %0";
	}

      return "mov %1, %0; mov %R1, %R0";
    }

  gcc_assert (REG_P (operands[1]));

  if (REGNO (operands[1]) & 1)
    /* Use two store word instructions to synthesise a store double.  */
    return "st.w %1, %0 ; st.w %R1, %R0 ";

  return "st.dw %1, %0";
}

/* The scalar views and a full register save each use one register.  */
static unsigned int
c33_hard_regno_nregs (unsigned int regno, machine_mode mode)
{
  if (C33_FP_REGNO_P (regno))
    return mode == V4SImode ? 1 : CEIL (GET_MODE_SIZE (mode), 8);
  return default_hard_regno_nregs (regno, mode);
}

static unsigned char
c33_class_max_nregs (reg_class_t rclass, machine_mode mode)
{
  if (rclass == FP_REGS)
    return c33_hard_regno_nregs (FIRST_FP_REGNUM, mode);
  return default_class_max_nregs (rclass, mode);
}

/* Moving a double takes two instructions unless both registers are SIMD.  */
static int
c33_register_move_cost (machine_mode mode, reg_class_t from, reg_class_t to)
{
  if (TARGET_C33_MMU && mode == DFmode && (from != FP_REGS || to != FP_REGS))
    return 4;
  return 2;
}

/* Implement TARGET_HARD_REGNO_MODE_OK.  */

static bool
c33_hard_regno_mode_ok (unsigned int regno, machine_mode mode)
{
  if (C33_FP_REGNO_P (regno))
    return TARGET_C33_MMU && (mode == SFmode || mode == DFmode
                              || mode == V4SImode);
  if (TARGET_C33_MMU && mode == DFmode)
    return regno < 15;
  return (GET_MODE_SIZE (mode) <= 4
	  || ((regno & 1) == 0 && (regno != 0 || TARGET_C33_MMU)));
}

/* Implement TARGET_MODES_TIEABLE_P.  */

static bool
c33_modes_tieable_p (machine_mode mode1, machine_mode mode2)
{
  if (TARGET_C33_MMU && (FLOAT_MODE_P (mode1) || FLOAT_MODE_P (mode2)))
    return mode1 == mode2;
  return (mode1 == mode2
	  || (GET_MODE_SIZE (mode1) <= 4 && GET_MODE_SIZE (mode2) <= 4));
}

static bool
c33_can_inline_p (tree caller, tree callee)
{
  tree caller_tree = DECL_FUNCTION_SPECIFIC_TARGET (caller);
  tree callee_tree = DECL_FUNCTION_SPECIFIC_TARGET (callee);

  /* Flags that may differ between caller and callee without preventing
     inlining.  V850 listed MASK_PROLOG_FUNCTION here, an option this target
     does not have; nothing in the C33 option set is inlining-safe to differ,
     so the set is empty.  */
  const unsigned HOST_WIDE_INT safe_flags = 0;

  if (!callee_tree)
    callee_tree = target_option_default_node;
  if (!caller_tree)
    caller_tree = target_option_default_node;
  if (callee_tree == caller_tree)
    return true;

  cl_target_option *caller_opts = TREE_TARGET_OPTION (caller_tree);
  cl_target_option *callee_opts = TREE_TARGET_OPTION (callee_tree);

  return ((caller_opts->x_target_flags & ~safe_flags)
	  == (callee_opts->x_target_flags & ~safe_flags));
}

/* The PE can multiply but lacks a hardware divide.  When a block
   needs both results, call the usual quotient helper once and recover
   the remainder from the low word of the product.  This also works for
   signed division, since the product and subtraction use word mode.  */
static void
c33_init_libfuncs (void)
{
  if (!TARGET_C33_MMU)
    set_optab_libfunc (udivmod_optab, SImode, "__udivsi3");
  set_optab_libfunc (sdivmod_optab, SImode, "__divsi3");
}

static void
c33_expand_divmod_libfunc (rtx libfunc, machine_mode mode, rtx num, rtx den,
			   rtx *quot_p, rtx *rem_p)
{
  gcc_assert (mode == SImode);
  num = copy_to_mode_reg (mode, num);
  den = copy_to_mode_reg (mode, den);
  rtx quot = emit_library_call_value (libfunc, NULL_RTX, LCT_CONST,
				      mode, num, mode, den, mode);
  quot = copy_to_mode_reg (mode, quot);
  rtx product = gen_reg_rtx (mode);
  emit_insn (gen_mulsi3 (product, quot, den));
  *quot_p = quot;
  *rem_p = expand_simple_binop (mode, MINUS, num, product,
				NULL_RTX, 1, OPTAB_DIRECT);
}


/* Initialize the GCC target structure.  */

#undef  TARGET_OPTION_OVERRIDE
#define TARGET_OPTION_OVERRIDE		c33_option_override

#undef TARGET_OVERLAP_OP_BY_PIECES_P
#define TARGET_OVERLAP_OP_BY_PIECES_P c33_overlap_op_by_pieces_p
#undef TARGET_USE_BY_PIECES_INFRASTRUCTURE_P
#define TARGET_USE_BY_PIECES_INFRASTRUCTURE_P c33_use_by_pieces_infrastructure_p

#undef  TARGET_MEMORY_MOVE_COST
#define TARGET_MEMORY_MOVE_COST 	c33_memory_move_cost

#undef  TARGET_ASM_ALIGNED_HI_OP
#define TARGET_ASM_ALIGNED_HI_OP "\t.hword\t"

#undef  TARGET_PRINT_OPERAND
#define TARGET_PRINT_OPERAND 		c33_print_operand
#undef  TARGET_PRINT_OPERAND_ADDRESS
#define TARGET_PRINT_OPERAND_ADDRESS 		c33_print_operand_address
#undef  TARGET_PRINT_OPERAND_PUNCT_VALID_P
#define TARGET_PRINT_OPERAND_PUNCT_VALID_P 	c33_print_operand_punct_valid_p

#undef TARGET_ASM_OUTPUT_ADDR_CONST_EXTRA
#define TARGET_ASM_OUTPUT_ADDR_CONST_EXTRA c33_output_addr_const_extra

#undef TARGET_CAN_FOLLOW_JUMP
#define TARGET_CAN_FOLLOW_JUMP c33_can_follow_jump

#undef  TARGET_ATTRIBUTE_TABLE
#define TARGET_ATTRIBUTE_TABLE c33_attribute_table

#undef  TARGET_INSERT_ATTRIBUTES
#define TARGET_INSERT_ATTRIBUTES c33_insert_attributes

#undef  TARGET_ASM_SELECT_SECTION
#define TARGET_ASM_SELECT_SECTION  c33_select_section

#undef  TARGET_ASM_UNIQUE_SECTION
#define TARGET_ASM_UNIQUE_SECTION  c33_unique_section

#undef  TARGET_SECTION_TYPE_FLAGS
#define TARGET_SECTION_TYPE_FLAGS  c33_section_type_flags

#undef  TARGET_USE_BLOCKS_FOR_CONSTANT_P
#define TARGET_USE_BLOCKS_FOR_CONSTANT_P c33_share_pool_entry_p
#undef  TARGET_ASM_SELECT_RTX_SECTION
#define TARGET_ASM_SELECT_RTX_SECTION  c33_select_rtx_section

#undef  TARGET_ASM_RELOC_RW_MASK
#define TARGET_ASM_RELOC_RW_MASK  c33_reloc_rw_mask

#undef  TARGET_ASM_INTEGER
#define TARGET_ASM_INTEGER c33_assemble_integer
#undef  TARGET_ASM_CONSTRUCTOR
#define TARGET_ASM_CONSTRUCTOR c33_asm_constructor
#undef  TARGET_ASM_DESTRUCTOR
#define TARGET_ASM_DESTRUCTOR c33_asm_destructor

/* The assembler supports switchable .bss sections, but
   c33_select_section doesn't yet make use of them.  */
#undef  TARGET_HAVE_SWITCHABLE_BSS_SECTIONS
#define TARGET_HAVE_SWITCHABLE_BSS_SECTIONS false

#undef  TARGET_ENCODE_SECTION_INFO
#define TARGET_ENCODE_SECTION_INFO c33_encode_section_info

#undef  TARGET_ASM_FILE_START_FILE_DIRECTIVE
#define TARGET_ASM_FILE_START_FILE_DIRECTIVE true

#undef  TARGET_RTX_COSTS
#define TARGET_RTX_COSTS c33_rtx_costs

#undef  TARGET_ADDRESS_COST
#define TARGET_ADDRESS_COST hook_int_rtx_mode_as_bool_0


#undef  TARGET_SCHED_ISSUE_RATE
#define TARGET_SCHED_ISSUE_RATE c33_issue_rate

#undef  TARGET_FUNCTION_VALUE_REGNO_P
#define TARGET_FUNCTION_VALUE_REGNO_P c33_function_value_regno_p
#undef  TARGET_FUNCTION_VALUE
#define TARGET_FUNCTION_VALUE c33_function_value
#undef  TARGET_LIBCALL_VALUE
#define TARGET_LIBCALL_VALUE c33_libcall_value

#undef  TARGET_FUNCTION_OK_FOR_SIBCALL
#define TARGET_FUNCTION_OK_FOR_SIBCALL c33_function_ok_for_sibcall

#undef  TARGET_PROMOTE_PROTOTYPES
#define TARGET_PROMOTE_PROTOTYPES hook_bool_const_tree_true

#undef  TARGET_RETURN_IN_MEMORY
#define TARGET_RETURN_IN_MEMORY c33_return_in_memory

#undef  TARGET_SCALAR_MODE_SUPPORTED_P
#define TARGET_SCALAR_MODE_SUPPORTED_P c33_scalar_mode_supported_p

#undef  TARGET_PASS_BY_REFERENCE
#define TARGET_PASS_BY_REFERENCE c33_pass_by_reference

#undef  TARGET_CALLEE_COPIES
#define TARGET_CALLEE_COPIES hook_bool_CUMULATIVE_ARGS_arg_info_true

#undef  TARGET_ARG_PARTIAL_BYTES
#define TARGET_ARG_PARTIAL_BYTES c33_arg_partial_bytes

#undef  TARGET_FUNCTION_ARG
#define TARGET_FUNCTION_ARG c33_function_arg

#undef  TARGET_FUNCTION_ARG_ADVANCE
#define TARGET_FUNCTION_ARG_ADVANCE c33_function_arg_advance


#undef  TARGET_CAN_ELIMINATE
#define TARGET_CAN_ELIMINATE c33_can_eliminate

#undef  TARGET_CONDITIONAL_REGISTER_USAGE
#define TARGET_CONDITIONAL_REGISTER_USAGE c33_conditional_register_usage

#undef  TARGET_ASM_TRAMPOLINE_TEMPLATE
#define TARGET_ASM_TRAMPOLINE_TEMPLATE c33_asm_trampoline_template

#undef  TARGET_ASM_FUNCTION_PROLOGUE
#define TARGET_ASM_FUNCTION_PROLOGUE c33_output_function_prologue
#undef  TARGET_TRAMPOLINE_INIT
#define TARGET_TRAMPOLINE_INIT c33_trampoline_init

#undef  TARGET_ASM_CAN_OUTPUT_MI_THUNK
#define TARGET_ASM_CAN_OUTPUT_MI_THUNK c33_can_output_mi_thunk
#undef  TARGET_ASM_OUTPUT_MI_THUNK
#define TARGET_ASM_OUTPUT_MI_THUNK c33_output_mi_thunk

#undef  TARGET_LEGITIMATE_CONSTANT_P
#define TARGET_LEGITIMATE_CONSTANT_P c33_legitimate_constant_p

#undef TARGET_HAVE_TLS
#define TARGET_HAVE_TLS C33_NATIVE_TLS
#undef TARGET_CANNOT_FORCE_CONST_MEM
#define TARGET_CANNOT_FORCE_CONST_MEM c33_cannot_force_const_mem
#undef TARGET_LEGITIMIZE_ADDRESS
#define TARGET_LEGITIMIZE_ADDRESS c33_legitimize_address
#undef TARGET_DELEGITIMIZE_ADDRESS
#define TARGET_DELEGITIMIZE_ADDRESS c33_delegitimize_address

#undef  TARGET_ADDR_SPACE_LEGITIMATE_ADDRESS_P
#define TARGET_ADDR_SPACE_LEGITIMATE_ADDRESS_P c33_legitimate_address_p

#undef  TARGET_CAN_USE_DOLOOP_P
#define TARGET_CAN_USE_DOLOOP_P can_use_doloop_if_innermost

#undef  TARGET_REGISTER_MOVE_COST
#define TARGET_REGISTER_MOVE_COST c33_register_move_cost
#undef  TARGET_HARD_REGNO_NREGS
#define TARGET_HARD_REGNO_NREGS c33_hard_regno_nregs
#undef  TARGET_CLASS_MAX_NREGS
#define TARGET_CLASS_MAX_NREGS c33_class_max_nregs

#undef  TARGET_HARD_REGNO_MODE_OK
#define TARGET_HARD_REGNO_MODE_OK c33_hard_regno_mode_ok

#undef  TARGET_MODES_TIEABLE_P
#define TARGET_MODES_TIEABLE_P c33_modes_tieable_p

/* Naming the flags register lets reorg fill a branch's delay slot with an
   instruction that clobbers the flags.  That is safe here because the
   branch has already decided whether it is taken by the time the slot
   runs, so the flags are dead: the slot is free to set up the *next*
   compare.  Nearly every C33 ALU instruction writes the flags, so without
   this almost nothing is eligible -- gcc 3.3.2 put 305 cmp, 110 add and
   69 sub into conditional slots in wiki.app where we managed 77, 11 and 9.

   reorg only engages this when the branch carries a REG_DEAD note for the
   register, so it applies to exactly the branches where the flags really
   are dead, and not to the compare-feeding-branch pair itself.  */
#undef TARGET_FLAGS_REGNUM
#define TARGET_FLAGS_REGNUM CC_REGNUM

#undef  TARGET_HAVE_SPECULATION_SAFE_VALUE
#define TARGET_HAVE_SPECULATION_SAFE_VALUE speculation_safe_value_not_needed

#undef TARGET_CAN_INLINE_P
#define TARGET_CAN_INLINE_P c33_can_inline_p

#undef  TARGET_INIT_LIBFUNCS
#define TARGET_INIT_LIBFUNCS c33_init_libfuncs

#undef  TARGET_EXPAND_DIVMOD_LIBFUNC
#define TARGET_EXPAND_DIVMOD_LIBFUNC c33_expand_divmod_libfunc

#undef  TARGET_ATOMIC_ALIGN_FOR_MODE
#define TARGET_ATOMIC_ALIGN_FOR_MODE c33_atomic_align_for_mode

#undef TARGET_DOCUMENTATION_NAME
#define TARGET_DOCUMENTATION_NAME "C33"

struct gcc_target targetm = TARGET_INITIALIZER;

#include "gt-c33.h"
