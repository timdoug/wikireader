/*
 * The callee half of the ABI test for the types that EPSON's GCC 3.3.2
 * lacks or lays out by rules of the target: vectors, complex numbers and
 * bit-fields. See ext-types.h.
 */
#include "ext-types.h"

#define F(ret, name, expr, ...) ret name (__VA_ARGS__) { return expr; }
FUNCTIONS (F)

/* Each argument is hashed byte by byte, so that one word in a wrong register
   or stack slot changes the result.  */
u32 hash (u32 h, const void *p, u32 n)
{
	const unsigned char *b = p;

	while (n--)
		h = h * 31 + *b++;
	return h;
}
