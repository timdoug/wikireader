/* Prototypes for c33.cc functions used in the md file & elsewhere.
   Copyright (C) 1999-2026 Free Software Foundation, Inc.

   This file is part of GCC.

   GCC is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3, or (at your option)
   any later version.

   GCC is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with GCC; see the file COPYING3.  If not see
   <http://www.gnu.org/licenses/>.  */

/* Function prototypes that cannot exist in c33.h due to dependency
   complications.  */
#ifndef GCC_C33_PROTOS_H
#define GCC_C33_PROTOS_H

extern void   expand_prologue               (void);
extern void   expand_epilogue               (bool);
extern void   c33_expand_eh_return_epilogue (void);
extern int    c33_handle_pragma            (int (*)(void), void (*)(int), char *);
extern int    compute_register_save_size    (long *);
extern int    compute_frame_size            (poly_int64, long *);
extern poly_int64 c33_frame_locals_size     (poly_int64);
extern void   c33_init_expanders           (void);

#ifdef RTX_CODE
extern void c33_output_symbol_ref (FILE *, rtx);
extern bool c33_output_shared_address (FILE *, rtx, machine_mode);
extern bool c33_tls_operand_p (rtx);
extern void c33_note_eh_function (rtx);
extern rtx c33_tls_address (rtx);
extern rtx c33_thread_pointer (void);
extern const char *c33_output_thread_pointer (rtx *);
extern rtx    c33_return_addr              (int);
extern void   c33_profile_hook             (void);
extern void   c33_expand_eh_return         (rtx);
extern bool   c33_expand_cpymem (rtx *);
extern void   c33_expand_compare_and_swap  (rtx *);
extern void   c33_expand_exchange  (rtx *);
extern void   c33_emit_memory_barrier (void);
extern const char *output_move_single       (rtx *);
extern const char *c33_output_extend    (rtx *, const char *);
extern bool        c33_dp_relative_address_p (rtx);
extern bool        c33_sep_data_symbol_p (rtx);
extern bool        c33_fdpic_expand_call (rtx, rtx, rtx);
extern void        c33_fdpic_restore_r15 (void);
extern bool        c33_symbolic_p (rtx);
extern bool        c33_sep_data_split_p (rtx);
extern bool        c33_dp_offset_address_p (rtx);
extern const char *c33_output_dp_address (rtx *);
extern bool        c33_short_memory_p (rtx);
extern bool        c33_bit_memory_p (rtx);
extern int         c33_move_length (rtx_insn *);
extern int         c33_bit_length (rtx_insn *);
extern bool        c33_uses_sp_p (rtx_insn *);
extern void        c33_expand_untyped_call (rtx, rtx);
extern int         c33_alu_length (rtx_insn *, int);
extern void        c33_expand_dword_addsub (rtx *, rtx (*) (rtx, rtx, rtx, rtx,
							     rtx, rtx));
extern int         c33_shift_length (rtx_insn *);
#ifdef HAVE_MACHINE_MODES
extern int    c33_adjust_insn_length       (rtx_insn *, int);
extern const char * c33_gen_movdi          (rtx *);
extern rtx    c33_gen_compare              (enum rtx_code, machine_mode,
					     rtx, rtx);
extern void c33_expand_sf_zero_branch (rtx *);
extern void c33_expand_fp_branch (rtx *);
extern void c33_split_movdf (rtx *);
extern bool c33_fp_memory_p (rtx);
extern bool c33_fp_word_memory_p (rtx);
extern bool c33_fp_reg_p (rtx);
extern const char *c33_output_fp_move (rtx *);
extern machine_mode  c33_select_cc_mode (RTX_CODE, rtx, rtx);
#endif
#endif /* RTX_CODE */

#ifdef TREE_CODE
extern int    c33_interrupt_function_p     (tree);
extern void   c33_output_aligned_bss       (FILE *, tree, const char *, unsigned HOST_WIDE_INT, int);
extern void   c33_output_common            (FILE *, tree, const char *, unsigned HOST_WIDE_INT, int);
extern void   c33_output_local             (FILE *, tree, const char *, unsigned HOST_WIDE_INT, int);
extern c33_data_area c33_get_data_area    (tree);
#endif

extern void ghs_pragma_section		    (struct cpp_reader *);
extern void ghs_pragma_interrupt	    (struct cpp_reader *);
extern void ghs_pragma_starttda		    (struct cpp_reader *);
extern void ghs_pragma_startsda		    (struct cpp_reader *);
extern void ghs_pragma_startzda		    (struct cpp_reader *);
extern void ghs_pragma_endtda		    (struct cpp_reader *);
extern void ghs_pragma_endsda		    (struct cpp_reader *);
extern void ghs_pragma_endzda		    (struct cpp_reader *);

#endif /* ! GCC_C33_PROTOS_H */
