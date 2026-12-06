GLIBC_PROVIDES dnl See aclocal.m4 in the top level source directory.
# Local configure fragment for sysdeps/c33.

# The C33 assembler takes ; for a comment and ` between statements.
libc_cv_asm_line_sep='`'
AC_DEFINE_UNQUOTED(ASM_LINE_SEP, $libc_cv_asm_line_sep)

# glibc runs on the extended core, with its MMU and the C33 Linux ELF ABI.
# Linux on the PE core lacks an MMU and runs FDPIC programs with musl.
AC_CACHE_CHECK([for the C33 Linux ELF ABI], [libc_cv_c33_elf_abi],
  [AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[
#if !defined __c33mmu__ || defined __FDPIC__
# error not the C33 Linux ELF ABI
#endif]])],
    [libc_cv_c33_elf_abi=yes], [libc_cv_c33_elf_abi=no])])
if test $libc_cv_c33_elf_abi != yes; then
  AC_MSG_ERROR([glibc needs the extended core's ELF ABI, -mcore=c33mmu])
fi
