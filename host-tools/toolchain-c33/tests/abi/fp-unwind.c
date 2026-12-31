/* C33ext libunwind. Build with -O2 -funwind-tables -lunwind and a
   linker that emits an EH frame header. Walk back to saved() and resume
   there without letting the clobbering function run its epilogue. */
#include <libunwind.h>
#include "fp-saved.h"

static volatile int resumed;

__attribute__ ((noinline)) static void
unwind_one (unsigned value)
{
  unw_context_t context;
  unw_cursor_t cursor;

  __asm__ volatile ("fmov.s %%s8,%0\n\t"
                    "itof.d %%d9,%0\n\t"
                    "vdup.w %%v10,%0\n\t"
                    "fmov.d %%d11,%%d9"
                    : : "r" (value) : "s8", "d9", "v10", "v11");
  if (unw_getcontext (&context) || unw_init_local (&cursor, &context)
      || unw_step (&cursor) != 1)
    return;
  resumed = 1;
  unw_resume (&cursor);
  resumed = 0;
}

int
main (void)
{
  if (!saved (unwind_one))
    return 1;
  return resumed ? 0 : 2;
}
