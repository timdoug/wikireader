/* int 3 raises SIGTRAP, which ends a program that has not caught it.  */
#define ABORT_INSTRUCTION asm ("int 3")
