/* Exercise both C33 register banks, overflow arguments, and a callback.
   Also runs on classic C33, where all scalars share the integer bank. */
#include <ffi.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

struct single { float f; };

static double mixed(int a, int b, int c, double d, int64_t i, float f,
		    double g, float h, double j, float k, double l, float m,
		    int n, float o, double p)
{
	if (a != 1 || b != 2 || c != 3 || d != 4.5 || i != INT64_C(0x123456789)
	    || f != 5.25f || g != 6.5 || h != 7.25f || j != 8.5 || k != 9.25f
	    || l != 10.5 || m != 11.25f || n != 12 || o != 13.25f)
		return -1;
	return p;
}

static struct single variadic(double start, double last, ...)
{
	va_list ap;
	va_start(ap, last);
	double tail = va_arg(ap, double);
	va_end(ap);
	return (struct single){start + 2 * last + 3 * tail};
}

static int64_t unbox(struct single s, int64_t value)
{
	return s.f == 43.0f ? value : -1;
}

#if FFI_CLOSURES
static void callback(ffi_cif *cif, void *result, void **a, void *data)
{
	(void)cif;
	*(double *)result = mixed(*(int *)a[0], *(int *)a[1], *(int *)a[2],
		*(double *)a[3], *(int64_t *)a[4], *(float *)a[5],
		*(double *)a[6], *(float *)a[7], *(double *)a[8],
		*(float *)a[9], *(double *)a[10], *(float *)a[11],
		*(int *)a[12], *(float *)a[13], *(double *)a[14]) + *(int *)data;
}
#endif

int main(void)
{
	ffi_type *d = &ffi_type_double, *f = &ffi_type_float, *i = &ffi_type_sint;
	ffi_type *types[] = {i, i, i, d, &ffi_type_sint64, f, d, f,
			     d, f, d, f, i, f, d};
	int ints[] = {1, 2, 3, 12};
	int64_t wide = INT64_C(0x123456789);
	double ds[] = {4.5, 6.5, 8.5, 10.5, 14.5}, result;
	float fs[] = {5.25f, 7.25f, 9.25f, 11.25f, 13.25f};
	void *args[] = {ints, ints+1, ints+2, ds, &wide, fs, ds+1, fs+1,
			ds+2, fs+2, ds+3, fs+3, ints+3, fs+4, ds+4};
	ffi_cif cif;

	if (ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 15, d, types) != FFI_OK)
		return 1;
	ffi_call(&cif, FFI_FN(mixed), &result, args);
	if (result != 14.5)
		return 2;
#if FFI_CLOSURES
	void *code;
	ffi_closure *closure = ffi_closure_alloc(sizeof(*closure), &code);
	if (!closure || ffi_prep_closure_loc(closure, &cif, callback,
					      ints, code) != FFI_OK)
		return 3;
	__typeof__(&mixed) call = (__typeof__(&mixed))code;
	result = call(1, 2, 3, 4.5, wide, 5.25f, 6.5, 7.25f, 8.5, 9.25f,
		      10.5, 11.25f, 12, 13.25f, 14.5);
	ffi_closure_free(closure);
	if (result != 15.5)
		return 4;
#endif
	ffi_type *fields[] = {f, NULL};
	ffi_type record = {0, 0, FFI_TYPE_STRUCT, fields};
	ffi_type *var_types[] = {d, d, d};
	void *var_args[] = {ds, ds+1, ds+2};
	struct single s;
	if (ffi_prep_cif_var(&cif, FFI_DEFAULT_ABI, 2, 3,
			     &record, var_types) != FFI_OK)
		return 5;
	ffi_call(&cif, FFI_FN(variadic), &s, var_args);
	if (s.f != 43.0f)
		return 6;

	ffi_type *pair[] = {&record, &ffi_type_sint64};
	void *values[] = {&s, &wide};
	int64_t out;
	if (ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 2, &ffi_type_sint64, pair) != FFI_OK)
		return 7;
	ffi_call(&cif, FFI_FN(unbox), &out, values);
	return out == wide ? 0 : 8;
}
